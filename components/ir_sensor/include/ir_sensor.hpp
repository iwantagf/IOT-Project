#pragma once

#include <cstdint>

#include "driver/gpio.h"
#include "esp_err.h"

class IrSensor {
public:
    explicit IrSensor(gpio_num_t pin,
                      bool active_low = true,
                      uint32_t debounce_ms = 50);

    ~IrSensor() = default;

    IrSensor(const IrSensor&) = delete;
    IrSensor& operator=(const IrSensor&) = delete;

    esp_err_t init();
    esp_err_t deinit();

    // Đọc tức thời (không lọc nhiễu)
    esp_err_t read_raw(bool* out_detected) const;

    // Đọc có lọc nhiễu (gọi định kỳ trong vòng lặp)
    esp_err_t update(bool* out_detected = nullptr);

    // Lấy trạng thái ổn định gần nhất sau khi lọc
    bool is_detected() const { return stable_state_; }

    gpio_num_t pin() const { return pin_; }

private:
    gpio_num_t pin_;
    bool active_low_;
    int64_t debounce_us_;

    bool initialized_ = false;
    bool stable_state_ = false;
    bool last_raw_state_ = false;
    int64_t last_change_us_ = 0;
};