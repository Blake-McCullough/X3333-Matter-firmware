// CozyLife single-channel LED controller (DOIT ESPC3-05 N4, ESP32-C3) as a Matter dimmable light.
#include <esp_matter.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <driver/ledc.h>
#include <nvs_flash.h>
#include <nvs.h>
#include <app/server/Server.h>
#include <app/server/CommissioningWindowManager.h>
#include <platform/CHIPDeviceLayer.h>
#include <algorithm>
#include "dimmer_math.h"
using namespace esp_matter;
using namespace chip::app::Clusters;
static constexpr char TAG[]="cozylife";
static constexpr int kPwmPin=6; // "C" output MOSFET gate, active high
// The board's button appears to share IO18 with USB D-, so it is deliberately unused:
// that keeps USB flashing and logs working.
static constexpr ledc_mode_t kMode=LEDC_LOW_SPEED_MODE;
static uint16_t light_id=0;
static bool on=false;
static uint8_t level=64;

static esp_err_t render(){
    esp_err_t e=ledc_set_duty(kMode,LEDC_CHANNEL_0,dimmer::duty(level,on));
    return e==ESP_OK?ledc_update_duty(kMode,LEDC_CHANNEL_0):e;
}
static void init_pwm(){
    ledc_timer_config_t t={};t.speed_mode=kMode;t.duty_resolution=LEDC_TIMER_13_BIT;
    t.timer_num=LEDC_TIMER_0;t.freq_hz=4000;t.clk_cfg=LEDC_AUTO_CLK;
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    ledc_channel_config_t c={};c.gpio_num=kPwmPin;c.speed_mode=kMode;c.channel=LEDC_CHANNEL_0;
    c.intr_type=LEDC_INTR_DISABLE;c.timer_sel=LEDC_TIMER_0;c.duty=0;c.hpoint=0;
    ESP_ERROR_CHECK(ledc_channel_config(&c));
}
static esp_err_t update(attribute::callback_type_t type,uint16_t ep,uint32_t cluster,uint32_t id,esp_matter_attr_val_t *v,void *){
    if(type!=attribute::PRE_UPDATE || ep==0 || ep!=light_id) return ESP_OK;
    if(cluster==OnOff::Id && id==OnOff::Attributes::OnOff::Id) on=v->val.b;
    else if(cluster==LevelControl::Id && id==LevelControl::Attributes::CurrentLevel::Id) level=std::min<uint8_t>(v->val.u8,254);
    else return ESP_OK;
    return render();
}
static void load_attribute(uint32_t cluster,uint32_t id){
    if(auto *a=attribute::get(light_id,cluster,id)){
        esp_matter_attr_val_t v=esp_matter_invalid(nullptr);
        if(attribute::get_val(a,&v)==ESP_OK) update(attribute::PRE_UPDATE,light_id,cluster,id,&v,nullptr);
    }
}
static esp_err_t identify(identification::callback_type_t,uint16_t,uint8_t,uint8_t,void*){return ESP_OK;}
static void event_cb(const chip::DeviceLayer::ChipDeviceEvent *e,intptr_t){
    using namespace chip::DeviceLayer;
    if(e->Type==DeviceEventType::kFabricRemoved && chip::Server::GetInstance().GetFabricTable().FabricCount()==0){
        auto &m=chip::Server::GetInstance().GetCommissioningWindowManager();
        if(!m.IsCommissioningWindowOpen()) m.OpenBasicCommissioningWindow(chip::System::Clock::Seconds16(300),chip::CommissioningWindowAdvertisement::kDnssdOnly);
    }
}
// Factory reset: power on 5 times, leaving it on for less than 10 seconds each time.
static void clear_boot_counter(void*){
    nvs_handle_t h;
    if(nvs_open("cozylife",NVS_READWRITE,&h)==ESP_OK){nvs_set_u8(h,"boots",0);nvs_commit(h);nvs_close(h);}
}
static bool increment_boot_counter(){
    nvs_handle_t h;uint8_t n=0;
    if(nvs_open("cozylife",NVS_READWRITE,&h)!=ESP_OK) return false;
    nvs_get_u8(h,"boots",&n);n=std::min<int>(n+1,5);
    nvs_set_u8(h,"boots",n==5?0:n);nvs_commit(h);nvs_close(h);return n==5;
}
static void reset_work(intptr_t){on=false;render();esp_matter::factory_reset();}

extern "C" void app_main(){
    init_pwm();
    esp_err_t e=nvs_flash_init();
    if(e==ESP_ERR_NVS_NO_FREE_PAGES || e==ESP_ERR_NVS_NEW_VERSION_FOUND){
        ESP_ERROR_CHECK(nvs_flash_erase());e=nvs_flash_init();
    }
    ESP_ERROR_CHECK(e);
    const bool reset=increment_boot_counter();
    static esp_timer_handle_t boot_timer=nullptr;
    esp_timer_create_args_t args={};args.callback=clear_boot_counter;args.name="bootcounter";
    if(esp_timer_create(&args,&boot_timer)==ESP_OK) esp_timer_start_once(boot_timer,10000000ULL);

    node::config_t nc;
    node_t *node=node::create(&nc,update,identify);
    if(!node){ESP_LOGE(TAG,"node create failed");abort();}
    endpoint::dimmable_light::config_t cfg;
    cfg.on_off.on_off=false;
    cfg.on_off.lighting.start_up_on_off=nullptr;                  // previous state after a power cut
    cfg.level_control.current_level=64;
    cfg.level_control.on_level=nullptr;                           // turn on at the last brightness
    cfg.level_control.lighting.start_up_current_level=nullptr;    // previous brightness
    endpoint_t *ep=endpoint::dimmable_light::create(node,&cfg,ENDPOINT_FLAG_NONE,nullptr);
    if(!ep){ESP_LOGE(TAG,"endpoint create failed");abort();}
    light_id=endpoint::get_id(ep);
    if(auto *a=attribute::get(light_id,LevelControl::Id,LevelControl::Attributes::CurrentLevel::Id)) attribute::set_deferred_persistence(a);
    ESP_ERROR_CHECK(esp_matter::start(event_cb));
    load_attribute(LevelControl::Id,LevelControl::Attributes::CurrentLevel::Id);
    load_attribute(OnOff::Id,OnOff::Attributes::OnOff::Id);
    if(reset) chip::DeviceLayer::PlatformMgr().ScheduleWork(reset_work,0);
}
