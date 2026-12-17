#pragma once

#include <cstdint>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_err.h"

struct BarrierConfig {
    gpio_num_t pwm_pin = GPIO_NUM_25;
    ledc_channel_t channel = LEDC_CHANNEL_0;
    ledc_timer_t timer = LEDC_TIMER_0;

    // Tùy chọn: chân nút nhấn giới hạn ở đáy (nối GPIO <-> GND, active LOW).
    // Để GPIO_NUM_NC nếu chỉ chạy thuần theo thời gian.
    gpio_num_t close_limit_pin = GPIO_NUM_NC;
    uint32_t close_timeout_ms = 1000;  // Timeout an toàn khi dùng nút nhấn

    int8_t open_speed = 40;         // Tốc độ mở (-100..100)
    int8_t close_speed = -40;       // Tốc độ đóng (-100..100)
    uint32_t open_time_ms = 220;    // Thời gian quay mở ~90°
    uint32_t close_time_ms = 200;   // Thời gian quay đóng ~90° (tinh chỉnh bù trọng lực)

    uint32_t stop_pulse_us = 1500;  // Xung dừng thật (chỉnh 1450..1550 nếu lệch 2 chiều)
    uint32_t pulse_range_us = 1000;
};

class ServoBarrier {
public:
    explicit ServoBarrier(const BarrierConfig& cfg = {});
    ~ServoBarrier();

    ServoBarrier(const ServoBarrier&) = delete;
    ServoBarrier& operator=(const ServoBarrier&) = delete;

    esp_err_t init();
    esp_err_t deinit();

    esp_err_t set_speed(int8_t speed_pct);
    esp_err_t stop(bool cut_pwm = true);
    esp_err_t open();
    esp_err_t close();

    bool is_open() const { return is_open_; }
    bool is_initialized() const { return initialized_; }

    static uint32_t speed_to_duty(int8_t speed_pct,
                                  uint32_t stop_pulse_us = 1500,
                                  uint32_t pulse_range_us = 1000);

private:
    static constexpr uint32_t PWM_FREQ_HZ = 50;
    static constexpr uint32_t PWM_PERIOD_US = 20000;
    static constexpr ledc_timer_bit_t DUTY_RES = LEDC_TIMER_14_BIT;
    static constexpr uint32_t MAX_DUTY = (1U << 14);
    static constexpr uint32_t BRAKE_MS = 40;

    static void delay_precise_ms(uint32_t ms);
    bool is_limit_hit() const;

    BarrierConfig cfg_;
    bool initialized_ = false;
    bool is_open_ = false;
};