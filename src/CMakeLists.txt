idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES rfid_rc522 lcd_i2c servo_barrier ir_sensor relay_ctrl mqtt_dashboard esp_timer freertos driver
    WHOLE_ARCHIVE
)
