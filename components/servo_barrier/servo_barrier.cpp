#include "servo_barrier.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

ServoBarrier::ServoBarrier(gpio_num_t pwm_pin,
                           ledc_channel_t channel,
                           ledc_timer_t timer,
                           uint8_t close_angle,
                           uint8_t open_angle,
                           uint32_t min_pulse_us,
                           uint32_t max_pulse_us)
    : pwm_pin_(pwm_pin),
      channel_(channel),
      timer_(timer),
      close_angle_(close_angle),
      open_angle_(open_angle),
      min_pulse_us_(min_pulse_us),
      max_pulse_us_(max_pulse_us),
      current_angle_(close_angle) {}

ServoBarrier::~ServoBarrier() {
    deinit();
}

uint32_t ServoBarrier::angle_to_duty(uint8_t angle, uint32_t min_pulse_us, uint32_t max_pulse_us) {
    if (angle > MAX_ANGLE) {
        angle = MAX_ANGLE;
    }
    const uint32_t pulse_us =
        min_pulse_us + (static_cast<uint32_t>(angle) * (max_pulse_us - min_pulse_us)) / MAX_ANGLE;
    return (pulse_us * MAX_DUTY) / PWM_PERIOD_US;
}

esp_err_t ServoBarrier::init() {
    if (initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (close_angle_ > MAX_ANGLE || open_angle_ > MAX_ANGLE || min_pulse_us_ >= max_pulse_us_) {
        return ESP_ERR_INVALID_ARG;
    }

    ledc_timer_config_t timer_cfg{};
    timer_cfg.speed_mode = LEDC_LOW_SPEED_MODE;
    timer_cfg.duty_resolution = DUTY_RES;
    timer_cfg.timer_num = timer_;
    timer_cfg.freq_hz = PWM_FREQ_HZ;
    timer_cfg.clk_cfg = LEDC_AUTO_CLK;

    esp_err_t err = ledc_timer_config(&timer_cfg);
    if (err != ESP_OK) {
        return err;
    }

    const uint32_t init_duty = angle_to_duty(close_angle_, min_pulse_us_, max_pulse_us_);

    ledc_channel_config_t ch_cfg{};
    ch_cfg.gpio_num = pwm_pin_;
    ch_cfg.speed_mode = LEDC_LOW_SPEED_MODE;
    ch_cfg.channel = channel_;
    ch_cfg.intr_type = LEDC_INTR_DISABLE;
    ch_cfg.timer_sel = timer_;
    ch_cfg.duty = init_duty;
    ch_cfg.hpoint = 0;

    err = ledc_channel_config(&ch_cfg);
    if (err != ESP_OK) {
        return err;
    }

    current_angle_ = close_angle_;
    initialized_ = true;
    return ESP_OK;
}

esp_err_t ServoBarrier::deinit() {
    if (!initialized_) {
        return ESP_OK;
    }

    esp_err_t err = ledc_stop(LEDC_LOW_SPEED_MODE, channel_, 0);
    initialized_ = false;
    return err;
}

esp_err_t ServoBarrier::set_angle(uint8_t angle) {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (angle > MAX_ANGLE) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t duty = angle_to_duty(angle, min_pulse_us_, max_pulse_us_);
    esp_err_t err = ledc_set_duty(LEDC_LOW_SPEED_MODE, channel_, duty);
    if (err != ESP_OK) {
        return err;
    }

    err = ledc_update_duty(LEDC_LOW_SPEED_MODE, channel_);
    if (err != ESP_OK) {
        return err;
    }

    current_angle_ = angle;
    return ESP_OK;
}

esp_err_t ServoBarrier::move_smooth(uint8_t target_angle, uint8_t step_deg, uint32_t step_delay_ms) {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (target_angle > MAX_ANGLE || step_deg == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    if (current_angle_ == target_angle) {
        return ESP_OK;
    }

    int cur = current_angle_;
    const int target = target_angle;
    const int step = (target > cur) ? static_cast<int>(step_deg) : -static_cast<int>(step_deg);

    while (cur != target) {
        cur += step;
        if ((step > 0 && cur > target) || (step < 0 && cur < target)) {
            cur = target;
        }
        esp_err_t err = set_angle(static_cast<uint8_t>(cur));
        if (err != ESP_OK) {
            return err;
        }
        vTaskDelay(pdMS_TO_TICKS(step_delay_ms));
    }

    return ESP_OK;
}

esp_err_t ServoBarrier::open(bool smooth) {
    return smooth ? move_smooth(open_angle_) : set_angle(open_angle_);
}

esp_err_t ServoBarrier::close(bool smooth) {
    return smooth ? move_smooth(close_angle_) : set_angle(close_angle_);
}