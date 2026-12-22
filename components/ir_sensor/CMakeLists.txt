idf_component_register(
    SRCS "ir_sensor.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_gpio esp_timer
)