idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES rfid_rc522 lcd_i2c esp_timer freertos driver servo_barrier
    WHOLE_ARCHIVE
)