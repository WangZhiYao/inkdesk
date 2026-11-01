set(MODEL_DIR "${CMAKE_SOURCE_DIR}/models/${INKDESK_MODEL}")

idf_component_register(
    SRCS "${MODEL_DIR}/board.c" "${MODEL_DIR}/panel.c" "${MODEL_DIR}/layout.c"
    INCLUDE_DIRS "${MODEL_DIR}"
    REQUIRES epd gfx
    PRIV_REQUIRES charger esp_driver_gpio esp_driver_i2c esp_driver_spi esp_driver_ledc esp_adc
                 fatfs wear_levelling esp_driver_sdspi sdmmc
)
