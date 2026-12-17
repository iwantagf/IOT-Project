idf_component_register(
    SRCS "servo_barrier.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_ledc esp_driver_gpio esp_timer freertos
)