idf_component_register(
    SRCS "relay_ctrl.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_gpio freertos
)
