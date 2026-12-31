#pragma once

#include <cstdint>

#include "driver/gpio.h"
#include "esp_err.h"

struct Dht22Reading {
    float temperature_c = 0.0f;
    float humidity_pct = 0.0f;
    bool fire_alert = false;
    bool valid = false;
};

class Dht22Sensor {
public:
    static constexpr float DEFAULT_FIRE_TEMP_C = 50.0f;
    static constexpr float DEFAULT_FIRE_HYSTERESIS_C = 5.0f;  // Phải nguội dưới (ngưỡng - 5°C) mới tắt báo cháy
    static constexpr float DEFAULT_RAPID_RISE_C = 5.0f;
    static constexpr int64_t MIN_SAMPLE_INTERVAL_US = 2000000LL;  // DHT22 tối thiểu 2s/lần

    explicit Dht22Sensor(gpio_num_t data_pin = GPIO_NUM_32,
                         float fire_threshold_c = DEFAULT_FIRE_TEMP_C);
    ~Dht22Sensor() = default;

    Dht22Sensor(const Dht22Sensor&) = delete;
    Dht22Sensor& operator=(const Dht22Sensor&) = delete;

    esp_err_t init();
    esp_err_t deinit();

    // Đọc cảm biến (tôn trọng chu kỳ tối thiểu 2s, trả về dữ liệu mới nhất nếu gọi sớm hơn)
    esp_err_t read(Dht22Reading* out_reading);

    Dht22Reading last_reading() const { return last_reading_; }
    bool is_fire_alert() const { return last_reading_.valid && last_reading_.fire_alert; }
    float fire_threshold_c() const { return fire_threshold_c_; }
    void set_fire_threshold_c(float threshold_c) { fire_threshold_c_ = threshold_c; }

    // Tiện ích giải mã 5 byte thô từ DHT22 (public để unit test)
    static bool decode_frame(const uint8_t raw[5], float* out_temp_c, float* out_hum_pct);

private:
    int wait_level(int expected_level, uint32_t timeout_us) const;
    esp_err_t read_raw_frame(uint8_t out_raw[5]);

    gpio_num_t data_pin_;
    float fire_threshold_c_;
    bool initialized_ = false;
    int64_t last_read_us_ = 0;
    float prev_temp_c_ = 0.0f;
    bool has_prev_temp_ = false;
    Dht22Reading last_reading_{};
};
