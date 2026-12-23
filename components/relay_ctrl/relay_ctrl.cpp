#include "relay_ctrl.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

RelayCtrl::RelayCtrl(gpio_num_t pin, bool active_low)
    : pin_(pin), active_low_(active_low) {}

RelayCtrl::~RelayCtrl() {
    deinit();
}

uint32_t RelayCtrl::level_for(bool on) const {
    if (active_low_) {
        return on ? 0U : 1U;
    }
    return on ? 1U : 0U;
}

esp_err_t RelayCtrl::init() {
    if (initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!GPIO_IS_VALID_OUTPUT_GPIO(pin_)) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t off_level = level_for(false);

    // Pre-load OFF level before enabling output driver to prevent boot glitch
    esp_err_t err = gpio_set_level(pin_, off_level);
    if (err != ESP_OK) {
        return err;
    }

    gpio_config_t io_conf{};
    io_conf.pin_bit_mask = (1ULL << static_cast<uint32_t>(pin_));
    io_conf.mode = GPIO_MODE_OUTPUT;
    io_conf.pull_up_en = GPIO_PULLUP_DISABLE;
    io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_conf.intr_type = GPIO_INTR_DISABLE;

    err = gpio_config(&io_conf);
    if (err != ESP_OK) {
        return err;
    }

    err = gpio_set_level(pin_, off_level);
    if (err != ESP_OK) {
        return err;
    }

    initialized_ = true;
    is_on_ = false;
    return ESP_OK;
}

esp_err_t RelayCtrl::deinit() {
    if (!initialized_) {
        return ESP_OK;
    }

    gpio_set_level(pin_, level_for(false));
    esp_err_t err = gpio_reset_pin(pin_);
    initialized_ = false;
    is_on_ = false;
    return err;
}

esp_err_t RelayCtrl::set(bool on) {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = gpio_set_level(pin_, level_for(on));
    if (err == ESP_OK) {
        is_on_ = on;
    }
    return err;
}

esp_err_t RelayCtrl::on() {
    return set(true);
}

esp_err_t RelayCtrl::off() {
    return set(false);
}

esp_err_t RelayCtrl::toggle() {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    return set(!is_on_);
}

esp_err_t RelayCtrl::pulse(uint32_t duration_ms) {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = on();
    if (err != ESP_OK) {
        return err;
    }

    if (duration_ms > 0) {
        vTaskDelay(pdMS_TO_TICKS(duration_ms));
    }

    return off();
}
