#include "ir_sensor.hpp"

#include "esp_timer.h"

IrSensor::IrSensor(gpio_num_t pin, bool active_low, uint32_t debounce_ms)
    : pin_(pin),
      active_low_(active_low),
      debounce_us_(static_cast<int64_t>(debounce_ms) * 1000LL) {}

esp_err_t IrSensor::init() {
    if (initialized_) {
        return ESP_ERR_INVALID_STATE;
    }

    gpio_config_t io_conf{};
    io_conf.pin_bit_mask = (1ULL << static_cast<uint32_t>(pin_));
    io_conf.mode = GPIO_MODE_INPUT;
    io_conf.pull_up_en = GPIO_PULLUP_DISABLE;
    io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_conf.intr_type = GPIO_INTR_DISABLE;

    esp_err_t err = gpio_config(&io_conf);
    if (err != ESP_OK) {
        return err;
    }

    initialized_ = true;

    bool initial = false;
    err = read_raw(&initial);
    if (err != ESP_OK) {
        initialized_ = false;
        return err;
    }

    stable_state_ = initial;
    last_raw_state_ = initial;
    last_change_us_ = esp_timer_get_time();
    return ESP_OK;
}

esp_err_t IrSensor::deinit() {
    if (!initialized_) {
        return ESP_OK;
    }
    esp_err_t err = gpio_reset_pin(pin_);
    initialized_ = false;
    stable_state_ = false;
    last_raw_state_ = false;
    last_change_us_ = 0;
    return err;
}

esp_err_t IrSensor::read_raw(bool* out_detected) const {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (out_detected == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }

    const int level = gpio_get_level(pin_);
    *out_detected = active_low_ ? (level == 0) : (level != 0);
    return ESP_OK;
}

esp_err_t IrSensor::update(bool* out_detected) {
    bool raw = false;
    esp_err_t err = read_raw(&raw);
    if (err != ESP_OK) {
        return err;
    }

    const int64_t now_us = esp_timer_get_time();
    if (raw != last_raw_state_) {
        last_raw_state_ = raw;
        last_change_us_ = now_us;
    } else if ((now_us - last_change_us_) >= debounce_us_) {
        stable_state_ = raw;
    }

    if (out_detected != nullptr) {
        *out_detected = stable_state_;
    }
    return ESP_OK;
}