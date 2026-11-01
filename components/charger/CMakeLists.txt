idf_component_register(
    SRCS "charger.c" "charger_regs.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_i2c # charger.h 公共头 include driver/i2c_master.h, 须公共依赖
)
