idf_component_register(SRCS "main.cpp" INCLUDE_DIRS "." PRIV_REQUIRES esp_matter esp_driver_ledc nvs_flash app_update esp_timer)
set_property(TARGET ${COMPONENT_LIB} PROPERTY CXX_STANDARD 17)
target_compile_options(${COMPONENT_LIB} PRIVATE -DCHIP_HAVE_CONFIG_H)
