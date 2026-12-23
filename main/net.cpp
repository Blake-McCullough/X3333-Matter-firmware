// Diagnostics, Wi-Fi supervision and recovery. Nothing here erases fabrics or Wi-Fi credentials.
#include "app.h"
#include <cstring>
#include <esp_attr.h>
#include <esp_bt.h>
#include <esp_event.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <app/InteractionModelEngine.h>
#include <app/server/Server.h>
#include <platform/CHIPDeviceLayer.h>
namespace app {
static constexpr char TAG[]="x3333.net";
std::atomic<bool> ota_busy{false};
static constexpr uint32_t kMagic=0x33334C47;
// Survives crashes and software resets, not power loss. Costs no flash writes.
struct Retained { uint32_t magic; uint16_t boot; uint8_t next,count,recovery_reboots,pad[3]; Event ev[kEvents]; };
static RTC_NOINIT_ATTR Retained kept;
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static esp_reset_reason_t reason=ESP_RST_UNKNOWN;
static std::atomic<uint32_t> disconnects{0},reconnects{0},subscriptions{0};
static std::atomic<int> last_reason{0};
static std::atomic<int64_t> chip_alive_us{0};

void log_event(Ev e,int32_t arg){
    const uint32_t up=esp_timer_get_time()/1000000;
    portENTER_CRITICAL(&mux);
    kept.ev[kept.next]={up,kept.boot,static_cast<uint8_t>(e),0,arg};
    kept.next=(kept.next+1)%kEvents; if(kept.count<kEvents) kept.count=kept.count+1;
    portEXIT_CRITICAL(&mux);
}
int copy_events(Event (&out)[kEvents]){
    portENTER_CRITICAL(&mux);
    const int n=kept.count;
    for(int i=0;i<n;i++) out[i]=kept.ev[(kept.next+kEvents-n+i)%kEvents];
    portEXIT_CRITICAL(&mux);
    return n;
}
void net_early_init(){
    reason=esp_reset_reason();
    if(reason==ESP_RST_POWERON || kept.magic!=kMagic || kept.next>=kEvents || kept.count>kEvents){
        memset(&kept,0,sizeof kept); kept.magic=kMagic;
    }
    kept.boot=kept.boot+1;
    log_event(Ev::Boot,reason);
}
bool power_was_lost(){ return reason==ESP_RST_POWERON || reason==ESP_RST_BROWNOUT; }

static void on_wifi(void*,esp_event_base_t base,int32_t id,void *data){
    static bool ever=false,was_up=true; static int logged=-1;
    if(base==WIFI_EVENT && id==WIFI_EVENT_STA_CONNECTED){
        if(ever) reconnects++;
        ever=was_up=true; log_event(Ev::WifiUp,static_cast<wifi_event_sta_connected_t*>(data)->channel);
    } else if(base==WIFI_EVENT && id==WIFI_EVENT_STA_DISCONNECTED){
        const int r=static_cast<wifi_event_sta_disconnected_t*>(data)->reason;
        // While the access point is down this fires every few seconds. Log each new reason once.
        if(r!=logged || was_up) log_event(Ev::WifiDown,r);
        logged=r;was_up=false;
        disconnects++;last_reason=r;
    } else if(base==IP_EVENT && id==IP_EVENT_STA_GOT_IP) log_event(Ev::Ipv4,0);
    else if(base==IP_EVENT && id==IP_EVENT_GOT_IP6){
        const auto t=esp_netif_ip6_get_addr_type(&static_cast<ip_event_got_ip6_t*>(data)->ip6_info.ip);
        log_event(Ev::Ipv6,t);
    }
}
static bool wifi_connected(wifi_ap_record_t *ap=nullptr){ wifi_ap_record_t t; return esp_wifi_sta_get_ap_info(ap?ap:&t)==ESP_OK; }

// Credentials saved during pairing use a "first match" scan. With several access points sharing a name,
// scan every channel and take the strongest. Only changes the scan fields, and only while disconnected.
static void prefer_strongest_ap(){
    wifi_config_t c={};
    if(esp_wifi_get_config(WIFI_IF_STA,&c)==ESP_OK && c.sta.ssid[0] && c.sta.scan_method!=WIFI_ALL_CHANNEL_SCAN){
        c.sta.scan_method=WIFI_ALL_CHANNEL_SCAN;c.sta.sort_method=WIFI_CONNECT_AP_BY_SIGNAL;
        esp_wifi_set_config(WIFI_IF_STA,&c);
    }
    memset(&c,0,sizeof c);
}
static void tick(intptr_t){ // Matter thread, every 5 s
    const int64_t now=esp_timer_get_time(); chip_alive_us=now;
    static int64_t up_since=0,down_since=0,last_restart=0,low_since=0; static bool v6_reported=false;
    auto &server=chip::Server::GetInstance();
    const bool paired=server.GetFabricTable().FabricCount()>0, connected=wifi_connected();
    if(connected){
        if(!up_since){ up_since=now; v6_reported=false; }
        down_since=0; last_restart=0;
        if(now-up_since>600000000LL) kept.recovery_reboots=0;
        // Modem sleep makes the radio miss multicast (discovery) between beacons. It may only be turned
        // off once Bluetooth is fully released: the radio driver aborts if both are active without it.
        wifi_ps_type_t ps=WIFI_PS_NONE;
        if(esp_bt_controller_get_status()==ESP_BT_CONTROLLER_STATUS_IDLE && esp_wifi_get_ps(&ps)==ESP_OK && ps!=WIFI_PS_NONE)
            if(esp_wifi_set_ps(WIFI_PS_NONE)==ESP_OK) log_event(Ev::PowerSaveOff);
        esp_netif_t *n=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"); esp_ip6_addr_t a;
        if(n && now-up_since>30000000LL && esp_netif_get_ip6_linklocal(n,&a)!=ESP_OK){
            esp_netif_create_ip6_linklocal(n); // Matter needs this address
            if(!v6_reported){ v6_reported=true; log_event(Ev::Ipv6Missing); }
        }
        if(paired) web_start();
    } else {
        up_since=0; if(!down_since) down_since=now;
        const int64_t down=now-down_since;
        // The SDK retries every 5 s, but gives up for good if one esp_wifi_connect() call fails.
        // Restarting the station makes it start again.
        if(paired && !ota_busy && down>120000000LL && (!last_restart || now-last_restart>600000000LL)){
            last_restart=now; log_event(Ev::WifiRestart,down/1000000);
            esp_wifi_stop(); prefer_strongest_ap(); esp_wifi_start();
        }
        // Last resort, and only while the lights are off, as a restart blinks them. Backs off 30 min, 1 h, ... 8 h.
        const int64_t wait=1800000000LL<<(kept.recovery_reboots>4?4:kept.recovery_reboots);
        if(paired && !ota_busy && down>wait && lights_off()){
            kept.recovery_reboots=kept.recovery_reboots+1; log_event(Ev::RecoveryReboot,down/1000000); esp_restart();
        }
    }
    static int fabrics=-1; const int f=server.GetFabricTable().FabricCount();
    if(fabrics>=0 && f!=fabrics) log_event(f>fabrics?Ev::FabricAdded:Ev::FabricRemoved,f);
    fabrics=f;
    const uint32_t subs=chip::app::InteractionModelEngine::GetInstance()->GetNumActiveReadHandlers(chip::app::ReadHandler::InteractionType::Subscribe);
    if(subs!=subscriptions){ log_event(Ev::Subscriptions,(subscriptions<<8)|subs); subscriptions=subs; }
    const size_t heap=esp_get_free_heap_size();
    if(heap>=12288) low_since=0;
    else if(!low_since){ low_since=now; log_event(Ev::LowHeap,heap); }
    else if(now-low_since>300000000LL && lights_off() && !ota_busy){ log_event(Ev::RecoveryReboot,0); esp_restart(); }
}
static void timer_cb(void*){
    // If the Matter thread has not run for two minutes it is deadlocked: restart, keeping pairing and state.
    if(!ota_busy && chip_alive_us && esp_timer_get_time()-chip_alive_us>120000000LL){ log_event(Ev::StackHang); esp_restart(); }
    static std::atomic<bool> queued{false};
    if(!queued.exchange(true) && chip::DeviceLayer::PlatformMgr().ScheduleWork([](intptr_t p){ queued=false; tick(p); },0)!=CHIP_NO_ERROR) queued=false;
}
void net_start(){
    esp_event_handler_instance_register(WIFI_EVENT,ESP_EVENT_ANY_ID,on_wifi,nullptr,nullptr);
    esp_event_handler_instance_register(IP_EVENT,ESP_EVENT_ANY_ID,on_wifi,nullptr,nullptr);
    chip_alive_us=esp_timer_get_time();
    esp_timer_create_args_t a={};a.callback=timer_cb;a.name="supervisor"; static esp_timer_handle_t t;
    if(esp_timer_create(&a,&t)==ESP_OK) esp_timer_start_periodic(t,5000000);
    else ESP_LOGE(TAG,"no supervisor timer");
}
NetStatus net_status(){
    NetStatus s; wifi_ap_record_t ap={};
    if(wifi_connected(&ap)){
        s.connected=true;s.rssi=ap.rssi;s.channel=ap.primary;
        snprintf(s.bssid,sizeof s.bssid,"%02x:%02x:%02x:%02x:%02x:%02x",ap.bssid[0],ap.bssid[1],ap.bssid[2],ap.bssid[3],ap.bssid[4],ap.bssid[5]);
    }
    wifi_ps_type_t ps=WIFI_PS_MIN_MODEM; esp_wifi_get_ps(&ps); s.power_save=ps;
    s.ble_off=esp_bt_controller_get_status()==ESP_BT_CONTROLLER_STATUS_IDLE;
    s.disconnects=disconnects;s.reconnects=reconnects;s.last_reason=last_reason;s.subscriptions=subscriptions;
    { ChipLock l; s.fabrics=chip::Server::GetInstance().GetFabricTable().FabricCount(); }
    s.heap=esp_get_free_heap_size();s.min_heap=esp_get_minimum_free_heap_size();s.largest_block=heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    s.reset_reason=reason;s.boot=kept.boot;
    return s;
}
}
