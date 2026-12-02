#pragma once

#include <cstdint>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_err.h"

class ServoBarrier {
public:
    static constexpr uint8_t MAX_ANGLE = 180;
    static constexpr uint32_t PWM_FREQ_HZ = 50;
    static constexpr uint32_t PWM_PERIOD_US = 20000;
    static constexpr ledc_timer_bit_t DUTY_RES = LEDC_TIMER_14_BIT;
    static constexpr uint32_t MAX_DUTY = (1U << DUTY_RES);  // 16384

    explicit ServoBarrier(gpio_num_t pwm_pin = GPIO_NUM_25,
                          ledc_channel_t channel = LEDC_CHANNEL_0,
                          ledc_timer_t timer = LEDC_TIMER_0,
                          uint8_t close_angle = 0,
                          uint8_t open_angle = 90,
                          uint32_t min_pulse_us = 500,
                          uint32_t max_pulse_us = 2500);
    ~ServoBarrier();

    ServoBarrier(const ServoBarrier&) = delete;
    ServoBarrier& operator=(const ServoBarrier&) = delete;

    static uint32_t angle_to_duty(uint8_t angle,
                                  uint32_t min_pulse_us = 500,
                                  uint32_t max_pulse_us = 2500);

    esp_err_t init();
    esp_err_t deinit();

    esp_err_t set_angle(uint8_t angle);
    esp_err_t move_smooth(uint8_t target_angle,
                          uint8_t step_deg = 2,
                          uint32_t step_delay_ms = 15);
    esp_err_t open(bool smooth = true);
    esp_err_t close(bool smooth = true);

    uint8_t current_angle() const { return current_angle_; }
    bool is_open() const { return current_angle_ == open_angle_; }

private:
    gpio_num_t pwm_pin_;
    ledc_channel_t channel_;
    ledc_timer_t timer_;
    uint8_t close_angle_;
    uint8_t open_angle_;
    uint32_t min_pulse_us_;
    uint32_t max_pulse_us_;
    uint8_t current_angle_;
    bool initialized_ = false;
};