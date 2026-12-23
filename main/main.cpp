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
#include <app/clusters/color-control-server/color-control-server.h>
#include <app/clusters/level-control/level-control.h>
#include <app/clusters/on-off-server/on-off-server.h>
#include <platform/CHIPDeviceLayer.h>
#include <cstring>
#include <algorithm>
#include <atomic>
#include "app.h"
using namespace esp_matter;
using namespace chip::app::Clusters;
static constexpr char TAG[]="x3333";
static uint16_t light_ids[3]={}; // RGB, C, W; preserve endpoint 1
static x3333::LightState lights[3];
static x3333::ColorState color;      // these four are only touched while holding the Matter lock
static x3333::Settings cfg;
static x3333::ColorEngine engine;
static std::atomic<bool> all_off{true};
static bool pwm_ready=false;
static constexpr int pins[]={19,18,17,16,4}; // R G B C W
static constexpr ledc_mode_t pwm_mode=LEDC_LOW_SPEED_MODE;
static const esp_partition_t *fallback=nullptr;
static esp_timer_handle_t fallback_timer=nullptr;
static esp_timer_handle_t reset_counter_timer=nullptr;
static bool commissioned=false; // only accessed on Matter event thread
static esp_err_t render(){
    if(!pwm_ready) return ESP_OK;
    const auto duties=x3333::output_duties(engine.render(color),lights,cfg);
    all_off=!lights[0].on&&!lights[1].on&&!lights[2].on;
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
// The SDK only updates the attributes of the active colour mode: after a hue/saturation command CurrentX
// and CurrentY keep their old values, and the other way round. A controller that reads the other pair sees
// the old colour and its picker jumps back. Once a change has settled, publish all of them for one colour.
// attribute::report() stores and reports without calling update(), so this cannot recurse, and running it
// only after 400 ms without changes keeps it out of the SDK's 100 ms transition steps.
static void report_color(chip::System::Layer*,void*){
    using namespace ColorControl::Attributes;
    const uint16_t ep=light_ids[0];
    if(!ep) return;
    color=engine.synchronized(color);
    const auto put=[ep](uint32_t id,esp_matter_attr_val_t v){ if(attribute::get(ep,ColorControl::Id,id)) attribute::report(ep,ColorControl::Id,id,&v); };
    // The active pair is reported again too: the SDK skips a report when a command returns to the value
    // it last sent itself, even though we have reported something else in between.
    put(CurrentHue::Id,esp_matter_uint8(color.hue));put(CurrentSaturation::Id,esp_matter_uint8(color.sat));
    put(CurrentX::Id,esp_matter_uint16(color.x));put(CurrentY::Id,esp_matter_uint16(color.y));
    put(EnhancedColorMode::Id,esp_matter_enum8(color.mode));put(ColorMode::Id,esp_matter_enum8(color.mode));
}
static bool matter_running=false;
static void color_changed(){ // Matter thread. Restarting the timer replaces the pending one.
    if(matter_running) chip::DeviceLayer::SystemLayer().StartTimer(chip::System::Clock::Milliseconds32(400),report_color,nullptr);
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
        if(id==CurrentHue::Id) color.hue=v->val.u8;
        else if(id==CurrentSaturation::Id) color.sat=v->val.u8;
        else if(id==CurrentX::Id) color.x=v->val.u16;
        else if(id==CurrentY::Id) color.y=v->val.u16;
        else if(id==ColorTemperatureMireds::Id) color.mired=v->val.u16;
        else if(id==ColorMode::Id) color.mode=v->val.u8;
        else return ESP_OK;
        color_changed();
    } else return ESP_OK;
    return render();
}
static void load_attribute(uint16_t ep,uint32_t cluster,uint32_t id){
    auto *a=attribute::get(ep,cluster,id);
    if(a){esp_matter_attr_val_t v=esp_matter_invalid(nullptr); if(attribute::get_val(a,&v)==ESP_OK) update(attribute::PRE_UPDATE,ep,cluster,id,&v,nullptr);}
}
// ESP-Matter saves startup attributes to NVS when first created, and saved values win over the config
// defaults, so set them on every boot from the user's settings. After anything but a power cut they are
// null ("keep previous"), so a crash or an update never visibly changes the lights.
static void apply_startup(int light){
    const auto plan=x3333::startup_plan(cfg.light[light],app::power_was_lost());
    const auto force=[ep=light_ids[light]](uint32_t cluster,uint32_t id,esp_matter_attr_val_t v){
        if(auto *a=attribute::get(ep,cluster,id)) if(attribute::set_val(a,&v)!=ESP_OK) ESP_LOGE(TAG,"Could not set startup attribute");
    };
    const auto value=[](int v){return v<0?nullable<uint8_t>():nullable<uint8_t>(static_cast<uint8_t>(v));};
    force(OnOff::Id,OnOff::Attributes::StartUpOnOff::Id,esp_matter_nullable_enum8(value(plan.on_off)));
    force(LevelControl::Id,LevelControl::Attributes::StartUpCurrentLevel::Id,esp_matter_nullable_uint8(value(plan.level)));
    if(light) return;
    using namespace ColorControl::Attributes;
    force(ColorControl::Id,StartUpColorTemperatureMireds::Id,esp_matter_nullable_uint16(nullable<uint16_t>()));
    if(cfg.startup_color && app::power_was_lost()){
        force(ColorControl::Id,ColorMode::Id,esp_matter_enum8(0));force(ColorControl::Id,EnhancedColorMode::Id,esp_matter_enum8(0));
        force(ColorControl::Id,CurrentHue::Id,esp_matter_uint8(cfg.startup_hue));force(ColorControl::Id,CurrentSaturation::Id,esp_matter_uint8(cfg.startup_sat));
    }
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
// Quick power cycles (each under 10 s): 3 or 4 clear the web password, 5 factory-reset the controller.
// Only real power-ons count, so a crash loop can never erase the pairing.
static uint8_t boots=0;
static void settle_boot_counter(void*){
    nvs_handle_t h;
    if(boots>=3) app::web_clear_password();
    if(boots && nvs_open("x3333",NVS_READWRITE,&h)==ESP_OK){nvs_set_u8(h,"boots",0);nvs_commit(h);nvs_close(h);}
    boots=0;
}
static bool increment_boot_counter(){
    if(esp_reset_reason()!=ESP_RST_POWERON) return false;
    nvs_handle_t h; uint8_t n=0;
    if(nvs_open("x3333",NVS_READWRITE,&h)!=ESP_OK) return false;
    nvs_get_u8(h,"boots",&n); n=std::min<int>(n+1,5);
    nvs_set_u8(h,"boots",n==5?0:n);nvs_commit(h);nvs_close(h);
    boots=n==5?0:n; return n==5;
}
// The installed WLED bootloader is not assumed to support rollback, so the application does it: a new
// version that crashes three times before it has run for a minute hands back to the other slot. This cannot
// help with an image that fails before app_main().
static void confirm_update(void*){
    nvs_handle_t h; char v[32]=""; size_t n=sizeof v; const char *now=esp_app_get_description()->version;
    if(nvs_open("x3333",NVS_READWRITE,&h)!=ESP_OK) return;
    if(nvs_get_str(h,"okver",v,&n)!=ESP_OK || strcmp(v,now)){ nvs_set_str(h,"okver",now);nvs_erase_key(h,"trial");nvs_commit(h);app::log_event(app::Ev::UpdateConfirmed); }
    nvs_close(h);
}
static void check_trial(){
    const auto why=esp_reset_reason();
    if(why!=ESP_RST_PANIC && why!=ESP_RST_INT_WDT && why!=ESP_RST_TASK_WDT && why!=ESP_RST_WDT) return;
    nvs_handle_t h; char v[32]=""; size_t n=sizeof v; uint8_t trial=0; const auto *me=esp_app_get_description();
    if(nvs_open("x3333",NVS_READWRITE,&h)!=ESP_OK) return;
    if(nvs_get_str(h,"okver",v,&n)==ESP_OK && !strcmp(v,me->version)){ nvs_close(h);return; }
    nvs_get_u8(h,"trial",&trial); trial++;
    const esp_partition_t *other=esp_ota_get_next_update_partition(nullptr); esp_app_desc_t d={};
    const bool back=trial>=3 && other && esp_ota_get_partition_description(other,&d)==ESP_OK && !strcmp(d.project_name,me->project_name);
    if(back) nvs_erase_key(h,"trial"); else nvs_set_u8(h,"trial",trial);
    nvs_commit(h);nvs_close(h);
    if(back && esp_ota_set_boot_partition(other)==ESP_OK){ app::log_event(app::Ev::Rollback);esp_restart(); }
}
static void load_settings(){
    nvs_handle_t h; x3333::Settings t; size_t n=sizeof t;
    if(nvs_open("x3333",NVS_READONLY,&h)!=ESP_OK) return;
    if(nvs_get_blob(h,"settings",&t,&n)==ESP_OK && n==sizeof t && t.valid()) cfg=t;
    nvs_close(h); engine.configure(cfg);
}
namespace app {
ChipLock::ChipLock():taken(lock::chip_stack_lock(portMAX_DELAY)==lock::SUCCESS){}
ChipLock::~ChipLock(){ if(taken) lock::chip_stack_unlock(); }
bool lights_off(){ return all_off; }
Snapshot snapshot(){ ChipLock l; Snapshot s; std::copy(std::begin(lights),std::end(lights),s.light); s.color=color; return s; }
x3333::Settings settings(){ ChipLock l; return cfg; }
esp_err_t apply_settings(const x3333::Settings &s,bool save){
    { ChipLock l; cfg=s; engine.configure(cfg); render(); color_changed(); }
    if(!save) return ESP_OK;
    nvs_handle_t h; esp_err_t e=nvs_open("x3333",NVS_READWRITE,&h); if(e!=ESP_OK) return e;
    e=nvs_set_blob(h,"settings",&s,sizeof s); if(e==ESP_OK) e=nvs_commit(h);
    nvs_close(h); return e;
}
// Web changes go through the same Matter clusters as Apple Home's, so every controller sees them.
static esp_err_t ok(chip::Protocols::InteractionModel::Status s){ return s==chip::Protocols::InteractionModel::Status::Success?ESP_OK:ESP_FAIL; }
esp_err_t web_set_on(int i,bool on){
    ChipLock l; return ok(OnOffServer::Instance().setOnOffValue(light_ids[i],on?OnOff::Commands::On::Id:OnOff::Commands::Off::Id,false));
}
esp_err_t web_set_level(int i,uint8_t level){
    ChipLock l; LevelControl::Commands::MoveToLevel::DecodableType c;
    c.level=level;c.transitionTime.SetNonNull(static_cast<uint16_t>(0));
    c.optionsMask.Set(LevelControl::OptionsBitmap::kExecuteIfOff);c.optionsOverride.Set(LevelControl::OptionsBitmap::kExecuteIfOff);
    return ok(LevelControlServer::MoveToLevel(light_ids[i],c));
}
static esp_err_t put_color(std::initializer_list<std::pair<uint32_t,esp_matter_attr_val_t>> values){
    // The SDK has no public "move to colour" call, so end its transition first and then write the attributes.
    ColorControlServer::Instance().stopAllColorTransitions(light_ids[0]);
    for(auto p:values) if(attribute::update(light_ids[0],ColorControl::Id,p.first,&p.second)!=ESP_OK) return ESP_FAIL;
    color_changed(); return ESP_OK;
}
esp_err_t web_set_hue_sat(uint8_t h,uint8_t s){
    using namespace ColorControl::Attributes; ChipLock l;
    return put_color({{CurrentHue::Id,esp_matter_uint8(h)},{CurrentSaturation::Id,esp_matter_uint8(s)},{EnhancedColorMode::Id,esp_matter_enum8(0)},{ColorMode::Id,esp_matter_enum8(0)}});
}
esp_err_t web_set_temperature(uint16_t m){
    using namespace ColorControl::Attributes; ChipLock l;
    return put_color({{ColorTemperatureMireds::Id,esp_matter_uint16(m)},{EnhancedColorMode::Id,esp_matter_enum8(2)},{ColorMode::Id,esp_matter_enum8(2)}});
}
}
static void reset_work(intptr_t){for(auto &light:lights) light.on=false;
    render();esp_matter::factory_reset();}
extern "C" void app_main(){
    app::net_early_init();
    init_pwm();
    // Never erase shared WLED NVS automatically. If full, physical recovery is required.
    ESP_ERROR_CHECK(nvs_flash_init());
    check_trial();
    load_settings();
    bool reset=increment_boot_counter();
    esp_timer_create_args_t boot_args={};boot_args.callback=settle_boot_counter;boot_args.name="bootcounter";
    if(esp_timer_create(&boot_args,&reset_counter_timer)==ESP_OK) esp_timer_start_once(reset_counter_timer,10000000ULL);
    esp_timer_create_args_t confirm_args={};confirm_args.callback=confirm_update;confirm_args.name="confirm"; esp_timer_handle_t confirm_timer;
    if(esp_timer_create(&confirm_args,&confirm_timer)==ESP_OK) esp_timer_start_once(confirm_timer,60000000ULL);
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
    apply_startup(0); // before delayed saving is switched on, which needs the Matter stack running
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
        apply_startup(i);
        if(auto *a=attribute::get(cluster::get(dimmer,LevelControl::Id),LevelControl::Attributes::CurrentLevel::Id)) attribute::set_deferred_persistence(a);
    }
    ESP_ERROR_CHECK(esp_matter::start(event_cb));
    app::net_start();
    {
    app::ChipLock lock;
    matter_running=true;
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
    }
    if(reset) chip::DeviceLayer::PlatformMgr().ScheduleWork(reset_work,0);
    if(fallback){esp_timer_create_args_t args={};args.callback=fallback_tick;args.name="wledfallback";
        if(esp_timer_create(&args,&fallback_timer)==ESP_OK) esp_timer_start_once(fallback_timer,900000000ULL);}
}
