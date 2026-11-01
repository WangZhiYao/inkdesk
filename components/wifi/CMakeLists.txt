idf_component_register(
    SRCS "wifi_mgr.c" "portal.c" "dns_hijack.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_wifi
    PRIV_REQUIRES esp_event esp_netif nvs_flash
                 esp_http_server esp_timer lwip
    EMBED_TXTFILES "portal.html"
)
