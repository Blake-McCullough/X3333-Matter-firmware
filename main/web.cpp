// Local web interface. Plain HTTP on the home network, no cloud. Everything except the static page,
// login and first-time password setup needs a session token sent in a custom header, which other
// websites cannot make a browser send.
#include "app.h"
#include "ota_check.h"
#include <cstdarg>
#include <cstring>
#include <memory>
#include <new>
#include <esp_app_desc.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_ota_ops.h>
#include <esp_random.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>
#include <nvs.h>
#include <app/clusters/ota-requestor/OTARequestorInterface.h>
namespace app {
static constexpr char TAG[]="x3333.web";
extern const uint8_t page_start[] asm("_binary_index_html_gz_start");
extern const uint8_t page_end[] asm("_binary_index_html_gz_end");
static httpd_handle_t server=nullptr;

// ---------------------------------------------------------------- password and sessions
struct Secret { uint8_t salt[16],hash[32]; };
static constexpr unsigned kIterations=4000;
static constexpr int64_t kSetupWindowUs=600000000LL,kSessionUs=12*3600*1000000LL;
struct Session { char token[33]; int64_t used; };
static Session sessions[3]; // only touched by the single httpd task
static int failures=0; static int64_t locked_until=0;

static bool load_secret(Secret &s){
    nvs_handle_t h; size_t n=sizeof s;
    if(nvs_open("x3333",NVS_READONLY,&h)!=ESP_OK) return false;
    const bool ok=nvs_get_blob(h,"webpw",&s,&n)==ESP_OK&&n==sizeof s; nvs_close(h); return ok;
}
static bool derive(const char *pw,const uint8_t (&salt)[16],uint8_t (&out)[32]){
    return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,reinterpret_cast<const uint8_t*>(pw),strlen(pw),salt,sizeof salt,kIterations,sizeof out,out)==0;
}
static bool save_password(const char *pw){
    Secret s; esp_fill_random(s.salt,sizeof s.salt); if(!derive(pw,s.salt,s.hash)) return false;
    nvs_handle_t h; if(nvs_open("x3333",NVS_READWRITE,&h)!=ESP_OK) return false;
    const bool ok=nvs_set_blob(h,"webpw",&s,sizeof s)==ESP_OK&&nvs_commit(h)==ESP_OK; nvs_close(h); return ok;
}
void web_clear_password(){
    nvs_handle_t h; if(nvs_open("x3333",NVS_READWRITE,&h)==ESP_OK){ nvs_erase_key(h,"webpw"); nvs_commit(h); nvs_close(h); }
}
static bool same(const void *a,const void *b,size_t n){
    const auto *x=static_cast<const volatile uint8_t*>(a),*y=static_cast<const volatile uint8_t*>(b); uint8_t d=0;
    while(n--) d|=*x++^*y++;
    return !d;
}
// A password can only be created shortly after someone physically powers the controller on.
static bool setup_open(){ return power_was_lost()&&esp_timer_get_time()<kSetupWindowUs; }
static bool authorized(httpd_req_t *r){
    char t[33]=""; const int64_t now=esp_timer_get_time();
    if(httpd_req_get_hdr_value_str(r,"X-Session",t,sizeof t)==ESP_OK&&strlen(t)==32)
        for(auto &s:sessions) if(s.token[0]&&now-s.used<kSessionUs&&same(s.token,t,32)){ s.used=now; return true; }
    return false;
}

// ---------------------------------------------------------------- helpers
static esp_err_t reply(httpd_req_t *r,const char *status,const char *json){
    httpd_resp_set_status(r,status);httpd_resp_set_type(r,"application/json");httpd_resp_set_hdr(r,"Cache-Control","no-store");
    return httpd_resp_sendstr(r,json);
}
static esp_err_t fail(httpd_req_t *r,const char *status,const char *text){
    char b[200]; snprintf(b,sizeof b,"{\"error\":\"%s\"}",text); return reply(r,status,b);
}
static esp_err_t good(httpd_req_t *r){ return reply(r,"200 OK","{\"ok\":1}"); }
static bool read_body(httpd_req_t *r,char *b,size_t size){
    if(r->content_len>=size) return false;
    size_t n=0; int stalls=0;
    while(n<r->content_len){
        const int k=httpd_req_recv(r,b+n,r->content_len-n);
        if(k==HTTPD_SOCK_ERR_TIMEOUT&&++stalls<3) continue;
        if(k<=0) return false;
        n+=k;
    }
    b[n]=0; return true;
}
struct Text { // bounded string builder
    char *b; size_t size,n=0;
    void add(const char *f,...) __attribute__((format(printf,2,3))){
        if(n>=size) return;
        va_list a; va_start(a,f); const int k=vsnprintf(b+n,size-n,f,a); va_end(a); n+=k<0?0:k;
    }
    bool ok() const { return n<size; }
};
static constexpr size_t kJson=4096;
static esp_err_t send(httpd_req_t *r,const Text &t){ return t.ok()?reply(r,"200 OK",t.b):fail(r,"500 Internal Server Error","Response too large."); }
#define JSON_BUFFER(t) std::unique_ptr<char[]> t##_mem(new(std::nothrow) char[kJson]); if(!t##_mem) return fail(r,"503 Service Unavailable","Low on memory, try again."); Text t{t##_mem.get(),kJson}

// ---------------------------------------------------------------- handlers
static esp_err_t page(httpd_req_t *r){
    httpd_resp_set_type(r,"text/html; charset=utf-8");httpd_resp_set_hdr(r,"Content-Encoding","gzip");
    httpd_resp_set_hdr(r,"Cache-Control","no-cache");httpd_resp_set_hdr(r,"X-Frame-Options","DENY");
    httpd_resp_set_hdr(r,"Content-Security-Policy","default-src 'none';style-src 'unsafe-inline';script-src 'unsafe-inline';connect-src 'self';img-src data:;frame-ancestors 'none'");
    return httpd_resp_send(r,reinterpret_cast<const char*>(page_start),page_end-page_start);
}
static esp_err_t hello(httpd_req_t *r){ // public: only says which form to show
    Secret s; char b[64]; snprintf(b,sizeof b,"{\"password\":%d,\"setup\":%d}",load_secret(s),setup_open()); return reply(r,"200 OK",b);
}
static esp_err_t login(httpd_req_t *r){
    const int64_t now=esp_timer_get_time(); char pw[80]; Secret s; uint8_t h[32];
    if(now<locked_until) return fail(r,"429 Too Many Requests","Too many wrong passwords. Wait a minute.");
    if(!read_body(r,pw,sizeof pw)) return fail(r,"400 Bad Request","Bad request.");
    const bool ok=load_secret(s)&&derive(pw,s.salt,h)&&same(h,s.hash,32); memset(pw,0,sizeof pw);
    if(!ok){ if(++failures>=5){ failures=0;locked_until=now+60000000LL; log_event(Ev::LoginFailed); } return fail(r,"401 Unauthorized","Wrong password."); }
    failures=0; Session *slot=&sessions[0]; for(auto &x:sessions) if(x.used<slot->used) slot=&x;
    uint8_t rnd[16]; esp_fill_random(rnd,sizeof rnd); for(int i=0;i<16;i++) snprintf(slot->token+2*i,3,"%02x",rnd[i]);
    slot->used=now; log_event(Ev::Login);
    char b[64]; snprintf(b,sizeof b,"{\"token\":\"%.32s\"}",slot->token); return reply(r,"200 OK",b);
}
static esp_err_t set_password(httpd_req_t *r){ // first-time setup, or a change while signed in
    Secret s; char pw[80]; const bool have=load_secret(s);
    if(have?!authorized(r):!setup_open()) return fail(r,"403 Forbidden",have?"Sign in first.":"Turn the controller off and on, then set a password within 10 minutes.");
    // A custom header forces a cross-site page to ask permission first, which is never given.
    char x[4]; if(httpd_req_get_hdr_value_str(r,"X-X3333",x,sizeof x)!=ESP_OK) return fail(r,"403 Forbidden","Bad request.");
    if(!read_body(r,pw,sizeof pw)||strlen(pw)<8) return fail(r,"400 Bad Request","Use 8 to 79 characters.");
    const bool ok=save_password(pw); memset(pw,0,sizeof pw); memset(sessions,0,sizeof sessions);
    return ok?good(r):fail(r,"500 Internal Server Error","Could not save. Storage may be full.");
}
static esp_err_t get_state(httpd_req_t *r){
    JSON_BUFFER(t); const auto s=snapshot();
    t.add("{\"lights\":[");
    for(int i=0;i<3;i++) t.add("%s{\"on\":%d,\"level\":%d}",i?",":"",s.light[i].on,s.light[i].level);
    t.add("],\"mode\":%d,\"hue\":%d,\"sat\":%d,\"x\":%u,\"y\":%u,\"mired\":%u}",s.color.mode,s.color.hue,s.color.sat,s.color.x,s.color.y,s.color.mired);
    return send(r,t);
}
static esp_err_t get_settings(httpd_req_t *r){
    JSON_BUFFER(t); const auto s=settings(); static const char c[]="rgb";
    t.add("{");
    for(int i=0;i<3;i++){
        const auto &l=s.light[i];
        t.add("\"l%d_start\":%u,\"l%d_level\":%u,\"l%d_min\":%u,\"l%d_max\":%u,\"l%d_curve\":%u,",i,l.startup,i,l.startup_level,i,l.min_permille,i,l.max_permille,i,l.curve_x100);
        t.add("\"gain_%c\":%u,\"gamma_%c\":%u,\"px_%c\":%u,\"py_%c\":%u,",c[i],s.gain_permille[i],c[i],s.gamma_x100[i],c[i],s.primary[i][0],c[i],s.primary[i][1]);
    }
    t.add("\"white_x\":%u,\"white_y\":%u,\"hs_ref\":%u,\"start_color\":%u,\"start_hue\":%u,\"start_sat\":%u}",s.white[0],s.white[1],s.hs_reference,s.startup_color,s.startup_hue,s.startup_sat);
    return send(r,t);
}
static esp_err_t get_diag(httpd_req_t *r){
    JSON_BUFFER(t); const auto s=net_status(); const auto *d=esp_app_get_description(); const auto *run=esp_ota_get_running_partition();
    t.add("{\"version\":\"%.31s\",\"built\":\"%.15s\",\"slot\":\"%s\",\"slot_size\":%lu,\"uptime\":%lld,",d->version,d->date,run?run->label:"?",run?(unsigned long)run->size:0,esp_timer_get_time()/1000000);
    t.add("\"connected\":%d,\"rssi\":%d,\"channel\":%d,\"bssid\":\"%s\",\"power_save\":%d,\"ble_off\":%d,",s.connected,s.rssi,s.channel,s.bssid,s.power_save,s.ble_off);
    t.add("\"disconnects\":%lu,\"reconnects\":%lu,\"last_reason\":%d,\"subscriptions\":%lu,\"fabrics\":%lu,",(unsigned long)s.disconnects,(unsigned long)s.reconnects,s.last_reason,(unsigned long)s.subscriptions,(unsigned long)s.fabrics);
    t.add("\"heap\":%lu,\"min_heap\":%lu,\"block\":%lu,\"reset\":%d,\"boot\":%u,\"ip\":[",(unsigned long)s.heap,(unsigned long)s.min_heap,(unsigned long)s.largest_block,s.reset_reason,s.boot);
    if(esp_netif_t *n=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")){
        esp_netif_ip_info_t ip={}; esp_netif_get_ip_info(n,&ip); t.add("\"" IPSTR "\"",IP2STR(&ip.ip));
        esp_ip6_addr_t v6[CONFIG_LWIP_IPV6_NUM_ADDRESSES]; const int k=esp_netif_get_all_ip6(n,v6);
        for(int i=0;i<k;i++) t.add(",\"" IPV6STR "\"",IPV62STR(v6[i]));
    }
    static Event ev[kEvents]; const int n=copy_events(ev); t.add("],\"events\":[");
    for(int i=0;i<n;i++) t.add("%s[%u,%lu,%u,%ld]",i?",":"",ev[i].boot,(unsigned long)ev[i].uptime_s,ev[i].code,(long)ev[i].arg);
    t.add("]}"); return send(r,t);
}
static esp_err_t post_light(httpd_req_t *r){
    char b[96]; if(!read_body(r,b,sizeof b)) return fail(r,"400 Bad Request","Bad request.");
    int id=0,on=-1,level=-1,hue=-1,sat=-1,mired=-1;
    const bool ok=x3333::for_each_pair(b,[&](const char *k,const char *v){
        unsigned n; if(!x3333::parse_uint(v,1000,n)) return false;
        if(!strcmp(k,"id")&&n<3) id=n; else if(!strcmp(k,"on")&&n<2) on=n; else if(!strcmp(k,"level")&&n>0&&n<255) level=n;
        else if(!strcmp(k,"hue")&&n<255) hue=n; else if(!strcmp(k,"sat")&&n<255) sat=n; else if(!strcmp(k,"mired")&&n>=154&&n<=500) mired=n;
        else return false;
        return true;
    });
    if(!ok||(hue>=0)!=(sat>=0)||((hue>=0||mired>=0)&&id)) return fail(r,"400 Bad Request","Value out of range.");
    esp_err_t e=ESP_OK;
    if(level>0) e=web_set_level(id,level);
    if(e==ESP_OK&&hue>=0) e=web_set_hue_sat(hue,sat);
    if(e==ESP_OK&&mired>=0) e=web_set_temperature(mired);
    if(e==ESP_OK&&on>=0) e=web_set_on(id,on);
    return e==ESP_OK?good(r):fail(r,"500 Internal Server Error","The light did not accept that.");
}
static esp_err_t post_settings(httpd_req_t *r){
    std::unique_ptr<char[]> b(new(std::nothrow) char[1024]); if(!b||!read_body(r,b.get(),1024)) return fail(r,"400 Bad Request","Bad request.");
    auto s=settings(); bool save=false;
    const bool ok=x3333::for_each_pair(b.get(),[&](const char *k,const char *v){ if(!strcmp(k,"save")){ save=*v=='1'; return true; } return x3333::set_field(s,k,v); });
    if(!ok||!s.valid()) return fail(r,"400 Bad Request","One of those values is out of range.");
    return apply_settings(s,save)==ESP_OK?good(r):fail(r,"500 Internal Server Error","Could not save. Storage may be full.");
}
static void restart_soon(){ // leaves time for the reply, and for the lights' 3 s delayed state save
    static esp_timer_handle_t t; esp_timer_create_args_t a={};a.callback=[](void*){esp_restart();};a.name="restart";
    if(!t&&esp_timer_create(&a,&t)!=ESP_OK) return;
    esp_timer_start_once(t,4000000);
}
static esp_err_t post_restart(httpd_req_t *r){ restart_soon(); return good(r); }

static bool matter_ota_active(){
    ChipLock l; auto *o=chip::GetRequestorInstance();
    return o&&o->GetCurrentUpdateState()!=chip::app::Clusters::OtaSoftwareUpdateRequestor::OTAUpdateStateEnum::kIdle;
}
static esp_err_t post_ota(httpd_req_t *r){
    struct Busy { bool mine; Busy():mine(!ota_busy.exchange(true)){} ~Busy(){ if(mine) ota_busy=false; } } busy;
    httpd_resp_set_hdr(r,"Connection","close");
    if(!busy.mine||matter_ota_active()) return fail(r,"409 Conflict","Another update is already running.");
    const esp_partition_t *run=esp_ota_get_running_partition(),*part=esp_ota_get_next_update_partition(nullptr);
    if(!part||part==run) return fail(r,"500 Internal Server Error","No spare update slot.");
    constexpr size_t kChunk=4096; std::unique_ptr<uint8_t[]> b(new(std::nothrow) uint8_t[kChunk]); if(!b) return fail(r,"503 Service Unavailable","Low on memory, try again.");
    const size_t total=r->content_len; size_t done=0,have=0; int stalls=0; esp_ota_handle_t h=0; bool begun=false;
    const auto stop=[&](const char *status,const char *text){ if(begun) esp_ota_abort(h); log_event(Ev::WebOta,-1); return fail(r,status,text); };
    while(done<total){
        const int k=httpd_req_recv(r,reinterpret_cast<char*>(b.get())+have,std::min(kChunk-have,total-done));
        if(k==HTTPD_SOCK_ERR_TIMEOUT&&++stalls<6) continue;
        if(k<=0) return stop("408 Request Timeout","The upload was interrupted. Nothing was changed.");
        stalls=0;done+=k;have+=k;
        if(!begun){
            if(have<x3333::kOtaHeaderBytes&&done<total) continue;
            const auto c=x3333::check_ota_header(b.get(),have,total,part->size,esp_app_get_description()->project_name);
            if(c!=x3333::OtaCheck::Ok) return stop("422 Unprocessable Entity",x3333::ota_check_text(c));
            if(esp_ota_begin(part,OTA_WITH_SEQUENTIAL_WRITES,&h)!=ESP_OK) return stop("500 Internal Server Error","Could not open the update slot.");
            begun=true;
        }
        if(have==kChunk||done==total){
            if(esp_ota_write(h,b.get(),have)!=ESP_OK) return stop("500 Internal Server Error","Writing failed. The current firmware is unchanged.");
            have=0; vTaskDelay(1); // let Matter and Wi-Fi run between flash writes
        }
    }
    if(!begun) return stop("400 Bad Request","No file was received.");
    begun=false; // esp_ota_end releases the handle even when it fails; it checks the whole image's hash
    if(esp_ota_end(h)!=ESP_OK) return stop("422 Unprocessable Entity","The file is damaged. The current firmware is unchanged.");
    if(matter_ota_active()) return stop("409 Conflict","A Matter update started. Try again later.");
    if(esp_ota_set_boot_partition(part)!=ESP_OK) return stop("500 Internal Server Error","The new firmware was rejected. The current one is unchanged.");
    log_event(Ev::WebOta,1); busy.mine=false; // stay busy until the restart
    restart_soon(); return good(r);
}

// ---------------------------------------------------------------- server
using Handler=esp_err_t(*)(httpd_req_t*);
static esp_err_t guarded(httpd_req_t *r){
    if(!authorized(r)){ httpd_resp_set_hdr(r,"Connection","close"); return fail(r,"401 Unauthorized","Sign in first."); }
    return reinterpret_cast<Handler>(r->user_ctx)(r);
}
void web_start(){
    if(server) return;
    static int64_t next=0; const int64_t now=esp_timer_get_time(); if(now<next) return; next=now+60000000LL;
    if(esp_get_free_heap_size()<40960) return; // Matter comes first
    httpd_config_t c=HTTPD_DEFAULT_CONFIG();
    c.stack_size=7168;c.max_open_sockets=3;c.lru_purge_enable=true;c.max_uri_handlers=12;c.task_priority=tskIDLE_PRIORITY+2;c.recv_wait_timeout=5;c.send_wait_timeout=5;
    if(httpd_start(&server,&c)!=ESP_OK){ server=nullptr; ESP_LOGE(TAG,"start failed"); return; }
    const auto open=[&](const char *u,httpd_method_t m,Handler h){ httpd_uri_t d={};d.uri=u;d.method=m;d.handler=h;httpd_register_uri_handler(server,&d); };
    const auto lock=[&](const char *u,httpd_method_t m,Handler h){ httpd_uri_t d={};d.uri=u;d.method=m;d.handler=guarded;d.user_ctx=reinterpret_cast<void*>(h);httpd_register_uri_handler(server,&d); };
    open("/",HTTP_GET,page);open("/api/hello",HTTP_GET,hello);open("/api/login",HTTP_POST,login);open("/api/password",HTTP_POST,set_password);
    lock("/api/state",HTTP_GET,get_state);lock("/api/settings",HTTP_GET,get_settings);lock("/api/diag",HTTP_GET,get_diag);
    lock("/api/light",HTTP_POST,post_light);lock("/api/settings",HTTP_POST,post_settings);lock("/api/restart",HTTP_POST,post_restart);lock("/api/ota",HTTP_POST,post_ota);
}
}
