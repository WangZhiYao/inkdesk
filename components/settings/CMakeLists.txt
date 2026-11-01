idf_component_register(
    SRCS "settings.c" "schedule.c"
    INCLUDE_DIRS "include"
    REQUIRES todo weather wifi album model
    PRIV_REQUIRES esp_http_server esp_timer nvs_flash
    EMBED_TXTFILES "panel.html"
)
