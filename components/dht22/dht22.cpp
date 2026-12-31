#include "dht22.hpp"

#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"

namespace {
portMUX_TYPE g_dht_mux = portMUX_INITIALIZER_UNLOCKED;
}  // namespace

Dht22Sensor::Dht22Sensor(gpio_num_t data_pin, float fire_threshold_c)
    : data_pin_(data_pin), fire_threshold_c_(fire_threshold_c) {}

bool Dht22Sensor::decode_frame(const uint8_t raw[5], float* out_temp_c, float* out_hum_pct) {
    if (raw == nullptr || out_temp_c == nullptr || out_hum_pct == nullptr) {
        return false;
    }

    const uint8_t checksum = static_cast<uint8_t>((raw[0] + raw[1] + raw[2] + raw[3]) & 0xFF);
    if (checksum != raw[4]) {
        return false;
    }

    const uint16_t raw_hum = static_cast<uint16_t>((raw[0] << 8) | raw[1]);
    const uint16_t raw_temp = static_cast<uint16_t>(((raw[2] & 0x7F) << 8) | raw[3]);

    float hum = 0.0f;
    float temp = 0.0f;

    // DHT22 (AM2302): raw_hum <= 1000 (0..100.0%). Nếu raw_hum > 1000 -> kiểm tra định dạng DHT11
    if (raw_hum <= 1000) {
        hum = static_cast<float>(raw_hum) / 10.0f;
        temp = static_cast<float>(raw_temp) / 10.0f;
        if ((raw[2] & 0x80) != 0) {
            temp = -temp;
        }
    } else if (raw[0] <= 100 && raw[1] < 10 && raw[2] <= 80 && raw[3] < 10) {
        hum = static_cast<float>(raw[0]) + static_cast<float>(raw[1]) / 10.0f;
        temp = static_cast<float>(raw[2]) + static_cast<float>(raw[3]) / 10.0f;
    } else {
        return false;
    }

    if (hum < 0.0f || hum > 100.0f || temp < -40.0f || temp > 80.0f) {
        return false;
    }

    *out_hum_pct = hum;
    *out_temp_c = temp;
    return true;
}

esp_err_t Dht22Sensor::init() {
    if (initialized_) {
        return ESP_ERR_INVALID_STATE;
    }

    gpio_config_t io_cfg{};
    io_cfg.pin_bit_mask = (1ULL << static_cast<uint32_t>(data_pin_));
    io_cfg.mode = GPIO_MODE_INPUT_OUTPUT_OD;
    io_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    io_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_cfg.intr_type = GPIO_INTR_DISABLE;

    esp_err_t err = gpio_config(&io_cfg);
    if (err != ESP_OK) {
        return err;
    }

    gpio_set_level(data_pin_, 1);
    initialized_ = true;
    last_read_us_ = 0;
    has_prev_temp_ = false;
    last_reading_ = {};
    return ESP_OK;
}

esp_err_t Dht22Sensor::deinit() {
    if (!initialized_) {
        return ESP_OK;
    }
    esp_err_t err = gpio_reset_pin(data_pin_);
    initialized_ = false;
    last_reading_ = {};
    has_prev_temp_ = false;
    return err;
}

int Dht22Sensor::wait_level(int expected_level, uint32_t timeout_us) const {
    const int64_t start = esp_timer_get_time();
    while (gpio_get_level(data_pin_) == expected_level) {
        const int64_t elapsed = esp_timer_get_time() - start;
        if (elapsed > static_cast<int64_t>(timeout_us)) {
            return -1;
        }
    }
    return static_cast<int>(esp_timer_get_time() - start);
}

esp_err_t Dht22Sensor::read_raw_frame(uint8_t out_raw[5]) {
    auto attempt = [&](uint32_t start_low_us) -> esp_err_t {
        for (int i = 0; i < 5; ++i) {
            out_raw[i] = 0;
        }

        // Tín hiệu Start: kéo LOW (DHT22: 2ms, fallback DHT11: 18ms), sau đó nhả HIGH 20us
        gpio_set_level(data_pin_, 0);
        if (start_low_us >= 10000) {
            vTaskDelay(pdMS_TO_TICKS(start_low_us / 1000));
        } else {
            esp_rom_delay_us(start_low_us);
        }

        portENTER_CRITICAL(&g_dht_mux);

        gpio_set_level(data_pin_, 1);
        esp_rom_delay_us(20);

        // Chờ cảm biến phản hồi: LOW ~80us -> HIGH ~80us
        if (wait_level(1, 100) < 0 || wait_level(0, 120) < 0 || wait_level(1, 120) < 0) {
            portEXIT_CRITICAL(&g_dht_mux);
            return ESP_ERR_TIMEOUT;
        }

        // Đọc 40 bit dữ liệu
        for (int bit = 0; bit < 40; ++bit) {
            if (wait_level(0, 100) < 0) {
                portEXIT_CRITICAL(&g_dht_mux);
                return ESP_ERR_TIMEOUT;
            }
            const int high_us = wait_level(1, 120);
            if (high_us < 0) {
                portEXIT_CRITICAL(&g_dht_mux);
                return ESP_ERR_TIMEOUT;
            }
            if (high_us > 45) {
                out_raw[bit / 8] |= static_cast<uint8_t>(1U << (7 - (bit % 8)));
            }
        }

        portEXIT_CRITICAL(&g_dht_mux);
        return ESP_OK;
    };

    // Thử chuẩn DHT22 trước (2ms LOW); nếu timeout thì thử lại 18ms LOW cho cảm biến DHT11
    esp_err_t err = attempt(2000);
    if (err == ESP_ERR_TIMEOUT) {
        err = attempt(18000);
    }
    return err;
}

esp_err_t Dht22Sensor::read(Dht22Reading* out_reading) {
    if (!initialized_) {
        return ESP_ERR_INVALID_STATE;
    }

    const int64_t now_us = esp_timer_get_time();
    if (last_read_us_ != 0 && (now_us - last_read_us_) < MIN_SAMPLE_INTERVAL_US) {
        if (out_reading != nullptr) {
            *out_reading = last_reading_;
        }
        return last_reading_.valid ? ESP_OK : ESP_ERR_INVALID_STATE;
    }

    last_read_us_ = now_us;

    uint8_t raw[5]{};
    esp_err_t err = read_raw_frame(raw);
    if (err != ESP_OK) {
        return err;
    }

    float temp_c = 0.0f;
    float hum_pct = 0.0f;
    if (!decode_frame(raw, &temp_c, &hum_pct)) {
        return ESP_ERR_INVALID_CRC;
    }

    const bool rapid_rise = has_prev_temp_ && ((temp_c - prev_temp_c_) >= DEFAULT_RAPID_RISE_C);
    const float clear_threshold_c = fire_threshold_c_ - DEFAULT_FIRE_HYSTERESIS_C;
    const bool over_temp = last_reading_.fire_alert ? (temp_c >= clear_threshold_c)
                                                    : (temp_c >= fire_threshold_c_);
    prev_temp_c_ = temp_c;
    has_prev_temp_ = true;

    last_reading_.temperature_c = temp_c;
    last_reading_.humidity_pct = hum_pct;
    last_reading_.fire_alert = over_temp || rapid_rise;
    last_reading_.valid = true;

    if (out_reading != nullptr) {
        *out_reading = last_reading_;
    }
    return ESP_OK;
}
