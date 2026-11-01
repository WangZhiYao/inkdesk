idf_component_register(
    SRCS "cfg.c" "provider.c"
         "qweather/qweather_provider.c" "qweather/qweather_config.c"
         "qweather/qweather_parse.c" "qweather/weather_gzip.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "qweather"
    PRIV_REQUIRES esp_http_client esp-tls nvs_flash
)
