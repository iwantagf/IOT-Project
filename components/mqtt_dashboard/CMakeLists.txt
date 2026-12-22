idf_component_register(
    SRCS "mqtt_dashboard.cpp"
    INCLUDE_DIRS "include"
    REQUIRES mqtt esp_wifi esp_netif esp_event nvs_flash esp_timer freertos
)
