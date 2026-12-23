#include <esp_matter.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_ota_ops.h>
#include <esp_app_desc.h>
#include <esp_system.h>
#include <driver/ledc.h>
#include <nvs_flash.h>
#include <nvs.h>
#include <app/server/Server.h>
#include <app/server/CommissioningWindowManager.h>
#include <platform/CHIPDeviceLayer.h>
#include <cstring>
#include <algorithm>
#include "color_math.h"
using namespace esp_matter;
using namespace chip::app::Clusters;
static constexpr char TAG[]="x3333";
static uint16_t light_ids[3]={}; // RGB, C, W; preserve endpoint 1
static x3333::LightState lights[3];
static uint8_t hue=0,sat=0,mode=2;
static uint16_t x=20495,y=21561,mired=250;
static bool pwm_ready=false;
static constexpr int pins[]={19,18,17,16,4}; // R G B C W
static constexpr ledc_mode_t pwm_mode=LEDC_LOW_SPEED_MODE;
static const esp_partition_t *fallback=nullptr;
static esp_timer_handle_t fallback_timer=nullptr;
static esp_timer_handle_t reset_counter_timer=nullptr;
static bool commissioned=false; // only accessed on Matter event thread
static esp_err_t render(){
    if(!pwm_ready) return ESP_OK;
    x3333::RGB rgb;
    if(mode==0) rgb=x3333::hsv(hue*360.f/254.f,sat/254.f);
    else if(mode==1) rgb=x3333::xy(x/65536.f,y/65536.f);
    else rgb=x3333::temperature(mired);
    const auto duties=x3333::output_duties(rgb,lights);
    for(int i=0;i<5;i++){
        auto c=static_cast<ledc_channel_t>(i);
        esp_err_t e=ledc_set_duty(pwm_mode,c,duties[i]);
        if(e!=ESP_OK) return e;
        e=ledc_update_duty(pwm_mode,c); if(e!=ESP_OK) return e;
    }
    return ESP_OK;
}
static void init_pwm(){
    ledc_timer_config_t t={}; t.speed_mode=pwm_mode;t.duty_resolution=LEDC_TIMER_13_BIT;
    t.timer_num=LEDC_TIMER_0;t.freq_hz=1000;t.clk_cfg=LEDC_AUTO_CLK;
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    for(int i=0;i<5;i++){
        ledc_channel_config_t c={};c.gpio_num=pins[i];c.speed_mode=pwm_mode;
        c.channel=static_cast<ledc_channel_t>(i);c.intr_type=LEDC_INTR_DISABLE;
        c.timer_sel=LEDC_TIMER_0;c.duty=0;c.hpoint=0;
        ESP_ERROR_CHECK(ledc_channel_config(&c));
    }
    pwm_ready=true;
}
static esp_err_t update(attribute::callback_type_t type,uint16_t ep,uint32_t cluster,uint32_t id,esp_matter_attr_val_t *v,void *){
    if(type!=attribute::PRE_UPDATE || ep==0) return ESP_OK;
    int index=-1;
    for(int i=0;i<3;i++) if(light_ids[i]==ep) {index=i;break;}
    if(index<0) return ESP_OK;
    auto &light=lights[index];
    if(cluster==OnOff::Id && id==OnOff::Attributes::OnOff::Id) light.on=v->val.b;
    else if(cluster==LevelControl::Id && id==LevelControl::Attributes::CurrentLevel::Id) light.level=std::min<uint8_t>(v->val.u8,254);
    else if(index==0 && cluster==ColorControl::Id){
        using namespace ColorControl::Attributes;
        if(id==CurrentHue::Id) hue=v->val.u8;
        else if(id==CurrentSaturation::Id) sat=v->val.u8;
        else if(id==CurrentX::Id) x=v->val.u16;
        else if(id==CurrentY::Id) y=v->val.u16;
        else if(id==ColorTemperatureMireds::Id) mired=v->val.u16;
        else if(id==ColorMode::Id) mode=v->val.u8;
        else return ESP_OK;
    } else return ESP_OK;
    return render();
}
static void load_attribute(uint16_t ep,uint32_t cluster,uint32_t id){
    auto *a=attribute::get(ep,cluster,id);
    if(a){esp_matter_attr_val_t v=esp_matter_invalid(nullptr); if(attribute::get_val(a,&v)==ESP_OK) update(attribute::PRE_UPDATE,ep,cluster,id,&v,nullptr);}
}
// ESP-Matter saves startup attributes to NVS when first created, and saved values win over the
// config defaults. Controllers upgraded from v0.1/v0.2.0 therefore still hold "start OFF at 25%",
// so replace the saved values with null ("keep previous") before the Matter server starts.
static void restore_previous_state_on_boot(uint16_t ep){
    auto force=[ep](uint32_t cluster,uint32_t id,esp_matter_attr_val_t v){
        if(auto *a=attribute::get(ep,cluster,id)){
            if(attribute::set_val(a,&v)!=ESP_OK) ESP_LOGE(TAG,"Could not set startup attribute");
        }
    };
    force(OnOff::Id,OnOff::Attributes::StartUpOnOff::Id,esp_matter_nullable_enum8(nullable<uint8_t>()));
    force(LevelControl::Id,LevelControl::Attributes::StartUpCurrentLevel::Id,esp_matter_nullable_uint8(nullable<uint8_t>()));
    // Only present on the RGB endpoint.
    force(ColorControl::Id,ColorControl::Attributes::StartUpColorTemperatureMireds::Id,esp_matter_nullable_uint16(nullable<uint16_t>()));
}
static esp_err_t identify(identification::callback_type_t,uint16_t,uint8_t,uint8_t,void*){return ESP_OK;}
static void check_fallback(intptr_t){
    if(commissioned || chip::Server::GetInstance().GetFabricTable().FabricCount()!=0 || !fallback) return;
    for(auto &light:lights) light.on=false;
    render();
    if(esp_ota_set_boot_partition(fallback)==ESP_OK) esp_restart();
}
static void fallback_tick(void*){chip::DeviceLayer::PlatformMgr().ScheduleWork(check_fallback,0);}
static void event_cb(const chip::DeviceLayer::ChipDeviceEvent *e,intptr_t){
    using namespace chip::DeviceLayer;
    if(e->Type==DeviceEventType::kCommissioningComplete){
        commissioned=true;
        if(fallback_timer) esp_timer_stop(fallback_timer);
        if(esp_ota_get_running_partition()) esp_ota_mark_app_valid_cancel_rollback();
    } else if(e->Type==DeviceEventType::kFabricRemoved && chip::Server::GetInstance().GetFabricTable().FabricCount()==0){
        auto &manager=chip::Server::GetInstance().GetCommissioningWindowManager();
        if(!manager.IsCommissioningWindowOpen()) manager.OpenBasicCommissioningWindow(chip::System::Clock::Seconds16(300),chip::CommissioningWindowAdvertisement::kDnssdOnly);
    }
}
static void clear_boot_counter(void*){
    nvs_handle_t h;
    if(nvs_open("x3333",NVS_READWRITE,&h)==ESP_OK){nvs_set_u8(h,"boots",0);nvs_commit(h);nvs_close(h);}
}
static bool increment_boot_counter(){
    nvs_handle_t h; uint8_t n=0;
    if(nvs_open("x3333",NVS_READWRITE,&h)!=ESP_OK) return false;
    nvs_get_u8(h,"boots",&n); n=std::min<int>(n+1,5);
    nvs_set_u8(h,"boots",n==5?0:n);nvs_commit(h);nvs_close(h);return n==5;
}
static void reset_work(intptr_t){for(auto &light:lights) light.on=false;
    render();esp_matter::factory_reset();}
extern "C" void app_main(){
    init_pwm();
    // Never erase shared WLED NVS automatically. If full, physical recovery is required.
    ESP_ERROR_CHECK(nvs_flash_init());
    bool reset=increment_boot_counter();
    esp_timer_create_args_t boot_args={};boot_args.callback=clear_boot_counter;boot_args.name="bootcounter";
    if(esp_timer_create(&boot_args,&reset_counter_timer)==ESP_OK) esp_timer_start_once(reset_counter_timer,10000000ULL);
    // Only offer timed fallback if the other slot is identifiable as WLED.
    const esp_partition_t *other=esp_ota_get_next_update_partition(nullptr);
    esp_app_desc_t desc={};
    if(other && esp_ota_get_partition_description(other,&desc)==ESP_OK &&
        (strstr(desc.project_name,"WLED") || strstr(desc.project_name,"wled"))) fallback=other;
    node::config_t nc;
    node_t *node=node::create(&nc,update,identify);
    if(!node) abort();
    endpoint::extended_color_light::config_t config;
    config.on_off.on_off=false;
    config.on_off.lighting.start_up_on_off=nullptr; // null = previous state after a power failure
    config.level_control.current_level=64;
    config.level_control.on_level=nullptr; // null = turn on at the last brightness
    config.level_control.lighting.start_up_current_level=nullptr;
    config.color_control.color_mode=2;
    config.color_control.enhanced_color_mode=2;
    config.color_control.color_temperature.color_temperature_mireds=250;
    config.color_control.color_temperature.color_temp_physical_min_mireds=154;
    config.color_control.color_temperature.color_temp_physical_max_mireds=500;
    config.color_control.color_temperature.startup_color_temperature_mireds=nullptr;
    endpoint_t *ep=endpoint::extended_color_light::create(node,&config,ENDPOINT_FLAG_NONE,nullptr);
    if(!ep) abort();
    light_ids[0]=endpoint::get_id(ep);
    // Extended-color endpoint has XY and CCT by default. Add HSV for controller compatibility.
    auto *color=cluster::get(ep,ColorControl::Id);
    ESP_ERROR_CHECK(cluster::color_control::feature::hue_saturation::add(color,&config.color_control.hue_saturation));
    for(auto id:{ColorControl::Attributes::CurrentHue::Id,ColorControl::Attributes::CurrentSaturation::Id,ColorControl::Attributes::CurrentX::Id,ColorControl::Attributes::CurrentY::Id,ColorControl::Attributes::ColorTemperatureMireds::Id}){
        if(auto *a=attribute::get(color,id)) attribute::set_deferred_persistence(a);
    }
    if(auto *a=attribute::get(cluster::get(ep,LevelControl::Id),LevelControl::Attributes::CurrentLevel::Id)) attribute::set_deferred_persistence(a);
    // Dedicated dimmers use only their own output, not RGB white mixing.
    for(int i=1;i<3;i++){
        endpoint::dimmable_light::config_t dim;
        dim.on_off.on_off=false;
        dim.on_off.lighting.start_up_on_off=nullptr;
        dim.level_control.current_level=64;
        dim.level_control.on_level=nullptr;
        dim.level_control.lighting.start_up_current_level=nullptr;
        endpoint_t *dimmer=endpoint::dimmable_light::create(node,&dim,ENDPOINT_FLAG_NONE,nullptr);
        if(!dimmer) abort();
        light_ids[i]=endpoint::get_id(dimmer);
        if(auto *a=attribute::get(cluster::get(dimmer,LevelControl::Id),LevelControl::Attributes::CurrentLevel::Id)) attribute::set_deferred_persistence(a);
    }
    for(auto id:light_ids) restore_previous_state_on_boot(id);
    ESP_ERROR_CHECK(esp_matter::start(event_cb));
    // Mirror persisted attributes to the hardware. On/off applied last.
    load_attribute(light_ids[0],ColorControl::Id,ColorControl::Attributes::CurrentHue::Id);
    load_attribute(light_ids[0],ColorControl::Id,ColorControl::Attributes::CurrentSaturation::Id);
    load_attribute(light_ids[0],ColorControl::Id,ColorControl::Attributes::CurrentX::Id);
    load_attribute(light_ids[0],ColorControl::Id,ColorControl::Attributes::CurrentY::Id);
    load_attribute(light_ids[0],ColorControl::Id,ColorControl::Attributes::ColorTemperatureMireds::Id);
    load_attribute(light_ids[0],ColorControl::Id,ColorControl::Attributes::ColorMode::Id);
    for(auto id:light_ids){
        load_attribute(id,LevelControl::Id,LevelControl::Attributes::CurrentLevel::Id);
        load_attribute(id,OnOff::Id,OnOff::Attributes::OnOff::Id);
    }
    if(reset) chip::DeviceLayer::PlatformMgr().ScheduleWork(reset_work,0);
    if(fallback){esp_timer_create_args_t args={};args.callback=fallback_tick;args.name="wledfallback";
        if(esp_timer_create(&args,&fallback_timer)==ESP_OK) esp_timer_start_once(fallback_timer,900000000ULL);}
}
