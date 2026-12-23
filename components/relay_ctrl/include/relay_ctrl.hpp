#pragma once

#include <cstdint>

#include "driver/gpio.h"
#include "esp_err.h"

class RelayCtrl {
public:
    explicit RelayCtrl(gpio_num_t pin = GPIO_NUM_26, bool active_low = true);
    ~RelayCtrl();

    RelayCtrl(const RelayCtrl&) = delete;
    RelayCtrl& operator=(const RelayCtrl&) = delete;

    esp_err_t init();
    esp_err_t deinit();

    esp_err_t set(bool on);
    esp_err_t on();
    esp_err_t off();
    esp_err_t toggle();
    esp_err_t pulse(uint32_t duration_ms);

    bool is_initialized() const { return initialized_; }
    bool is_on() const { return is_on_; }
    gpio_num_t pin() const { return pin_; }

private:
    uint32_t level_for(bool on) const;

    gpio_num_t pin_;
    bool active_low_;
    bool initialized_ = false;
    bool is_on_ = false;
};
