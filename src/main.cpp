#include <array>
#include <cstdint>
#include <cstdio>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ir_sensor.hpp"
#include "lcd_i2c.hpp"
#include "rfid_rc522.hpp"
#include "servo_barrier.hpp"

namespace {

constexpr const char* TAG = "MAIN";

constexpr uint32_t IR_DEBOUNCE_MS = 50;
constexpr int64_t CLOSE_DELAY_MS = 1000;      // Đợi 1s sau khi xe qua hẳn mới đóng
constexpr int64_t NO_PASS_TIMEOUT_MS = 8000;  // Tự đóng nếu quẹt thẻ mà xe không đi qua
constexpr int64_t RFID_POLL_INTERVAL_MS = 100;
constexpr uint32_t LOOP_DELAY_MS = 20;

enum class GateState : uint8_t {
    IDLE,
    WAIT_CAR_PASS,
    CAR_PASSING,
    WAIT_CLOSE_DELAY,
};

void show_idle_screen(LCDI2C& oled, bool car_at_entry) {
    oled.print_line(0, "SMART PARKING");
    oled.print_line(2, car_at_entry ? "CAR DETECTED!" : "BARRIER: CLOSED");
    oled.print_line(4, "SCAN RFID CARD...");
    oled.print_line(6, "UID: ---");
}

void show_open_screen(LCDI2C& oled,
                      const std::array<uint8_t, 4>& uid,
                      const char* status_line) {
    char uid_buf[22];
    std::snprintf(uid_buf, sizeof(uid_buf), "UID: %02X:%02X:%02X:%02X",
                  uid[0], uid[1], uid[2], uid[3]);

    oled.print_line(0, "SMART PARKING");
    oled.print_line(2, "BARRIER: OPEN");
    oled.print_line(4, status_line);
    oled.print_line(6, uid_buf);
}

void close_and_reset(ServoBarrier& barrier,
                     LCDI2C& oled,
                     bool car_at_entry,
                     std::array<uint8_t, 4>& last_uid,
                     GateState& state) {
    oled.print_line(2, "BARRIER: CLOSING...");
    if (barrier.close() != ESP_OK) {
        ESP_LOGE(TAG, "Failed to close barrier");
    }
    last_uid.fill(0);
    state = GateState::IDLE;
    show_idle_screen(oled, car_at_entry);
}

}  // namespace

extern "C" void app_main(void) {
    vTaskDelay(pdMS_TO_TICKS(300));

    // 1. Khởi tạo OLED I2C (SDA=21, SCL=22, addr=0x3C)
    LCDI2C oled(I2C_NUM_0, GPIO_NUM_21, GPIO_NUM_22, 0x3C);
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < 3; ++i) {
        err = oled.init();
        if (err == ESP_OK) {
            break;
        }
        ESP_LOGW(TAG, "OLED init retry %d failed: %s", i + 1, esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OLED init failed: %s", esp_err_to_name(err));
        return;
    }

    oled.clear();
    oled.print_line(0, "SMART PARKING");
    oled.print_line(2, "INIT DEVICES...");

    // 2. Khởi tạo RFID RC522 (SPI2_HOST, RST=GPIO17)
    RC522 rfid(SPI2_HOST);
    err = rfid.init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "RC522 init failed: %s", esp_err_to_name(err));
        oled.print_line(2, "RFID INIT FAILED!");
        return;
    }

    uint8_t version = 0;
    if (rfid.read_version(&version) == ESP_OK) {
        ESP_LOGI(TAG, "MFRC522 Version: 0x%02X", version);
    }

    // 3. Khởi tạo Servo Barie 360° (GPIO25)
    BarrierConfig barrier_cfg{};
    barrier_cfg.pwm_pin = GPIO_NUM_25;
    barrier_cfg.open_speed = 25;
    barrier_cfg.close_speed = -25;
    barrier_cfg.open_time_ms = 300;
    barrier_cfg.close_time_ms = 280;

    ServoBarrier barrier(barrier_cfg);
    err = barrier.init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Servo init failed: %s", esp_err_to_name(err));
        oled.print_line(2, "SERVO INIT FAILED!");
        return;
    }

    // 4. Khởi tạo 2 cảm biến IR (Trước=GPIO34, Sau=GPIO35, Active-LOW)
    IrSensor ir_before(GPIO_NUM_34, true, IR_DEBOUNCE_MS);
    IrSensor ir_after(GPIO_NUM_35, true, IR_DEBOUNCE_MS);

    if (ir_before.init() != ESP_OK || ir_after.init() != ESP_OK) {
        ESP_LOGE(TAG, "IR sensor init failed");
        oled.print_line(2, "IR INIT FAILED!");
        return;
    }

    // 5. Vào trạng thái chờ
    GateState state = GateState::IDLE;
    bool prev_before_car = ir_before.is_detected();
    std::array<uint8_t, 4> last_uid{};
    int64_t open_start_ms = 0;
    int64_t clear_start_ms = 0;
    int64_t last_rfid_poll_ms = 0;

    show_idle_screen(oled, prev_before_car);
    ESP_LOGI(TAG, "System ready. Waiting for car / RFID card...");

    while (true) {
        bool before_car = false;
        bool after_car = false;
        ir_before.update(&before_car);
        ir_after.update(&after_car);

        const bool any_car = before_car || after_car;
        const int64_t now_ms = esp_timer_get_time() / 1000;

        switch (state) {
            case GateState::IDLE: {
                if (before_car != prev_before_car) {
                    prev_before_car = before_car;
                    show_idle_screen(oled, before_car);
                    ESP_LOGI(TAG, "IR_BEFORE: %s", before_car ? "CAR DETECTED" : "CLEAR");
                }

                if ((now_ms - last_rfid_poll_ms) >= RFID_POLL_INTERVAL_MS) {
                    last_rfid_poll_ms = now_ms;
                    std::array<uint8_t, 4> uid{};
                    err = rfid.read_uid(uid);

                    if (err == ESP_OK) {
                        ESP_LOGI(TAG, "Card UID: %02X:%02X:%02X:%02X -> OPEN BARRIER",
                                 uid[0], uid[1], uid[2], uid[3]);
                        last_uid = uid;
                        show_open_screen(oled, uid, "PLEASE ENTER...");

                        if (barrier.open() == ESP_OK) {
                            open_start_ms = now_ms;
                            state = GateState::WAIT_CAR_PASS;
                        } else {
                            ESP_LOGE(TAG, "Failed to open barrier");
                            show_idle_screen(oled, before_car);
                        }
                    } else if (err != ESP_ERR_NOT_FOUND) {
                        ESP_LOGW(TAG, "RC522 read error: %s", esp_err_to_name(err));
                    }
                }
                break;
            }

            case GateState::WAIT_CAR_PASS: {
                if (after_car) {
                    ESP_LOGI(TAG, "IR_AFTER triggered -> CAR PASSING");
                    show_open_screen(oled, last_uid, "CAR PASSING...");
                    state = GateState::CAR_PASSING;
                } else if (!any_car && (now_ms - open_start_ms >= NO_PASS_TIMEOUT_MS)) {
                    ESP_LOGI(TAG, "No car passed (timeout) -> CLOSE BARRIER");
                    close_and_reset(barrier, oled, before_car, last_uid, state);
                    prev_before_car = before_car;
                }
                break;
            }

            case GateState::CAR_PASSING: {
                if (!any_car) {
                    ESP_LOGI(TAG, "Car cleared both IRs -> wait %lld ms to close", CLOSE_DELAY_MS);
                    clear_start_ms = now_ms;
                    state = GateState::WAIT_CLOSE_DELAY;
                }
                break;
            }

            case GateState::WAIT_CLOSE_DELAY: {
                if (any_car) {
                    ESP_LOGW(TAG, "Object detected again -> hold barrier open");
                    state = GateState::CAR_PASSING;
                } else if ((now_ms - clear_start_ms) >= CLOSE_DELAY_MS) {
                    ESP_LOGI(TAG, "Safe to close -> CLOSE BARRIER");
                    close_and_reset(barrier, oled, before_car, last_uid, state);
                    prev_before_car = before_car;
                }
                break;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(LOOP_DELAY_MS));
    }
}