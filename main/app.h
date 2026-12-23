#pragma once
// Shared between main.cpp (lights), net.cpp (diagnostics, recovery) and web.cpp (local interface).
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <esp_err.h>
#include "color_math.h"
namespace app {
// ---- lights (main.cpp). Every call takes the Matter lock itself and may be made from any task.
struct Snapshot { x3333::LightState light[3]; x3333::ColorState color; };
Snapshot snapshot();
esp_err_t web_set_on(int light,bool on);
esp_err_t web_set_level(int light,uint8_t level);
esp_err_t web_set_hue_sat(uint8_t hue,uint8_t sat);
esp_err_t web_set_temperature(uint16_t mired);
x3333::Settings settings();
esp_err_t apply_settings(const x3333::Settings &s,bool save); // s must be valid()
bool lights_off();

// ---- diagnostics (net.cpp)
enum class Ev : uint8_t { Boot=1, WifiUp, WifiDown, Ipv4, Ipv6, PowerSaveOff, WifiRestart, RecoveryReboot, StackHang,
    FabricAdded, FabricRemoved, Subscriptions, LowHeap, WebOta, Login, LoginFailed, Rollback, UpdateConfirmed, Ipv6Missing };
struct Event { uint32_t uptime_s; uint16_t boot; uint8_t code,reserved; int32_t arg; };
constexpr int kEvents=32;
void log_event(Ev e,int32_t arg=0);
int copy_events(Event (&out)[kEvents]);      // oldest first
struct NetStatus {
    bool connected=false; int rssi=0,channel=0,power_save=0; bool ble_off=false; char bssid[18]="";
    uint32_t disconnects=0,reconnects=0; int last_reason=0;
    uint32_t subscriptions=0,fabrics=0; uint32_t heap=0,min_heap=0,largest_block=0; int reset_reason=0; uint16_t boot=0;
};
NetStatus net_status();                      // takes the Matter lock
void net_early_init();                       // before NVS: reset reason and retained event log
void net_start();                            // after Matter has started
bool power_was_lost();
extern std::atomic<bool> ota_busy;

// ---- web (web.cpp)
void web_start();                            // safe to call repeatedly
void web_clear_password();                   // physical recovery: 3 quick power cycles
struct ChipLock { ChipLock(); ~ChipLock(); bool taken; };
}
