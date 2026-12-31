idf_component_register(
    SRCS "dht22.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_gpio esp_timer freertos
)
