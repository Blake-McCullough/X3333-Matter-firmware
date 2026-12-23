#pragma once
// Header checks for an uploaded firmware file, made before any flash is written. Host tested.
// esp_ota_end() still verifies the complete image's checksum and SHA-256 afterwards.
#include <cstddef>
#include <cstdint>
#include <cstring>
namespace x3333 {
constexpr size_t kOtaHeaderBytes=288; // image header, first segment header, esp_app_desc_t
enum class OtaCheck { Ok, TooSmall, TooLarge, MatterContainer, NotFirmware, WrongChip, NotApplication, WrongProject };
inline OtaCheck check_ota_header(const uint8_t *d,size_t have,size_t total,size_t partition,const char *project){
    static const uint8_t matter[4]={0x1E,0xF1,0xEE,0x1B};
    if(have>=4&&!memcmp(d,matter,4)) return OtaCheck::MatterContainer;
    if(total>partition) return OtaCheck::TooLarge;
    if(have<kOtaHeaderBytes||total<65536) return OtaCheck::TooSmall;
    if(d[0]!=0xE9) return OtaCheck::NotFirmware;
    if(d[12]!=0||d[13]!=0) return OtaCheck::WrongChip; // 0 is the classic ESP32
    static const uint8_t app[4]={0x32,0x54,0xCD,0xAB};
    if(memcmp(d+32,app,4)) return OtaCheck::NotApplication;
    const char *name=reinterpret_cast<const char*>(d+80); // esp_app_desc_t::project_name[32]
    if(strnlen(name,32)>=32||strcmp(name,project)) return OtaCheck::WrongProject;
    return OtaCheck::Ok;
}
inline const char *ota_check_text(OtaCheck c){
    switch(c){
        case OtaCheck::Ok: return "ok";
        case OtaCheck::TooSmall: return "This file is too small to be firmware.";
        case OtaCheck::TooLarge: return "This file is too big for the update slot.";
        case OtaCheck::MatterContainer: return "This is a Matter .ota file. Upload x3333-matter.bin here instead.";
        case OtaCheck::NotFirmware: return "This is not an ESP32 firmware file.";
        case OtaCheck::WrongChip: return "This firmware is for a different ESP32 chip.";
        case OtaCheck::NotApplication: return "This is not an application image. Do not upload bootloaders or merged files.";
        case OtaCheck::WrongProject: return "This firmware was not built for the X3333.";
    }
    return "Unknown error.";
}
}
