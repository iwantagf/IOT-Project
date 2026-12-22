idf_component_register(
    SRCS "test_mqtt_dashboard.cpp"
    INCLUDE_DIRS "."
    REQUIRES unity mqtt_dashboard esp_timer freertos
)
