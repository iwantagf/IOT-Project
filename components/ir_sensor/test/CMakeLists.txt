idf_component_register(
    SRCS "test_ir_sensor.cpp"
    INCLUDE_DIRS "."
    REQUIRES unity ir_sensor esp_timer freertos
)