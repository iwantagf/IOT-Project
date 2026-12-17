#include "servo_barrier.hpp"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

ServoBarrier::ServoBarrier(const BarrierConfig& cfg) : cfg_(cfg) {}

ServoBarrier::~ServoBarrier() {
    deinit();
}

void ServoBarrier::delay_precise_ms(uint32_t ms) {
    const int64_t end_us = esp_timer_get_time() + static_cast<int64_t>(ms) * 1000;
    while (esp_timer_get_time() < end_us) {
        if (end_us - esp_timer_get_time() > 15000) {
            vTaskDelay(1);
        }
    }
}

bool ServoBarrier::is_limit_hit() const {
    return (cfg_.close_limit_pin != GPIO_NUM_NC) && (gpio_get_level(cfg_.close_limit_pin) == 0);
}

uint32_t ServoBarrier::speed_to_duty(int8_t speed_pct,
                                     uint32_t stop_pulse_us,
                                     uint32_t pulse_range_us) {
    if (speed_pct > 100) {
        speed_pct = 100;
    } else if (speed_pct < -100) {
        speed_pct = -100;
    }

    int32_t pulse_us = static_cast<int32_t>(stop_pulse_us) +
                       (static_cast<int32_t>(speed_pct) * static_cast<int32_t>(pulse_range_us)) / 100;
    if (pulse_us < 0) {
        pulse_us = 0;
    }

    return (static_cast<uint32_t>(pulse_us) * MAX_DUTY) / PWM_PERIOD_US;
}

esp_err_t ServoBarrier::init() {
    if (initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (cfg_.open_speed == 0 || cfg_.close_speed == 0 ||
        cfg_.open_speed < -100 || cfg_.open_speed > 100 ||
        cfg_.close_speed < -100 || cfg_.close_speed > 100 ||
        cfg_.open_time_ms == 0 || cfg_.close_time_ms == 0 ||
        cfg_.pulse_range_us == 0 || cfg_.stop_pulse_us <= cfg_.pulse_range_us) {
        return ESP_ERR_INVALID_ARG;
    }

    if (cfg_.close_limit_pin != GPIO_NUM_NC) {
        gpio_config_t io_cfg{};
        io_cfg.pin_bit_mask = (1ULL << cfg_.close_limit_pin);
        io_cfg.mode = GPIO_MODE_INPUT;
        io_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
        io_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        io_cfg.intr_type = GPIO_INTR_DISABLE;

        esp_err_t err = gpio_config(&io_cfg);
        if (err != ESP_OK) {
            return err;
        }
    }

    ledc_timer_config_t timer_cfg{};
    timer_cfg.speed_mode = LEDC_LOW_SPEED_MODE;
    timer_cfg.duty_resolution = DUTY_RES;
    timer_cfg.timer_num = cfg_.timer;
    timer_cfg.freq_hz = PWM_FREQ_HZ;
    timer_cfg.clk_cfg = LEDC_AUTO_CLK;

    esp_err_t err = ledc_timer_config(&timer_cfg);
    if (err != ESP_OK) {
        return err;
    }

    ledc_channel_config_t ch_cfg{};
    ch_cfg.gpio_num = cfg_.pwm_pin;
    ch_cfg.speed_mode = LEDC_LOW_SPEED_MODE;
    ch_cfg.channel = cfg_.channel;
    ch_cfg.intr_type = LEDC_INTR_DISABLE;
    ch_cfg.timer_sel = cfg_.timer;
    ch_cfg.duty = 0;
    ch_cfg.hpoint = 0;

    err = ledc_channel_config(&ch_cfg);
    if (err != ESP_OK) {
        return err;
    }

    initialized_ = true;
    is_open_ = false;
    return ESP_OK;
}

esp_err_t ServoBarrier::deinit() {
    if (!initialized_) {
        return ESP_OK;
    }

    esp_err_t err = ledc_stop(LEDC_LOW_SPEED_MODE, cfg_.channel, 0);
    initialized_ = false;
    is_open_ = false;
    return err;
}

esp_err_t ServoBarrier::set_speed(int8_t speed_pct) {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (speed_pct < -100 || speed_pct > 100) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t duty = speed_to_duty(speed_pct, cfg_.stop_pulse_us, cfg_.pulse_range_us);
    esp_err_t err = ledc_set_duty(LEDC_LOW_SPEED_MODE, cfg_.channel, duty);
    if (err != ESP_OK) {
        return err;
    }
    return ledc_update_duty(LEDC_LOW_SPEED_MODE, cfg_.channel);
}

esp_err_t ServoBarrier::stop(bool cut_pwm) {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = set_speed(0);
    if (err != ESP_OK) {
        return err;
    }

    if (cut_pwm) {
        delay_precise_ms(BRAKE_MS);
        err = ledc_set_duty(LEDC_LOW_SPEED_MODE, cfg_.channel, 0);
        if (err != ESP_OK) {
            return err;
        }
        return ledc_update_duty(LEDC_LOW_SPEED_MODE, cfg_.channel);
    }

    return ESP_OK;
}

esp_err_t ServoBarrier::open() {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (is_open_) {
        return ESP_OK;
    }

    esp_err_t err = set_speed(cfg_.open_speed);
    if (err != ESP_OK) {
        return err;
    }

    delay_precise_ms(cfg_.open_time_ms);

    err = stop(true);
    if (err != ESP_OK) {
        return err;
    }

    is_open_ = true;
    return ESP_OK;
}

esp_err_t ServoBarrier::close() {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!is_open_) {
        return ESP_OK;
    }

    esp_err_t err = set_speed(cfg_.close_speed);
    if (err != ESP_OK) {
        return err;
    }

    if (cfg_.close_limit_pin != GPIO_NUM_NC) {
        // Quay đóng đến khi thanh chắn chạm nút nhấn ở đáy (hoặc hết timeout an toàn)
        const int64_t end_us = esp_timer_get_time() + static_cast<int64_t>(cfg_.close_timeout_ms) * 1000;
        while (!is_limit_hit() && esp_timer_get_time() < end_us) {
            vTaskDelay(1);
        }
    } else {
        delay_precise_ms(cfg_.close_time_ms);
    }

    err = stop(true);
    if (err != ESP_OK) {
        return err;
    }

    is_open_ = false;
    return ESP_OK;
}