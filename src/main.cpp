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
#include "lcd_i2c.hpp"
#include "rfid_rc522.hpp"
#include "servo_barrier.hpp"

namespace {

constexpr const char* TAG = "MAIN";
constexpr int64_t BARRIER_HOLD_MS = 3000;

void show_idle_screen(LCDI2C& oled) {
    oled.print_line(0, "SMART PARKING");
    oled.print_line(2, "BARRIER: CLOSED");
    oled.print_line(4, "SCAN RFID CARD...");
    oled.print_line(6, "UID: ---");
}

void show_open_screen(LCDI2C& oled, const std::array<uint8_t, 4>& uid) {
    char uid_buf[22];
    std::snprintf(uid_buf, sizeof(uid_buf), "UID: %02X:%02X:%02X:%02X",
                  uid[0], uid[1], uid[2], uid[3]);

    oled.print_line(0, "SMART PARKING");
    oled.print_line(2, "BARRIER: OPEN");
    oled.print_line(4, "ACCESS GRANTED!");
    oled.print_line(6, uid_buf);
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

    // 4. Vào trạng thái chờ
    show_idle_screen(oled);
    ESP_LOGI(TAG, "System ready. Waiting for RFID card...");

    std::array<uint8_t, 4> last_uid{};
    int64_t last_scan_ms = 0;

    while (true) {
        std::array<uint8_t, 4> uid{};
        err = rfid.read_uid(uid);
        const int64_t now_ms = esp_timer_get_time() / 1000;

        if (err == ESP_OK) {
            last_scan_ms = now_ms;

            if (!barrier.is_open()) {
                ESP_LOGI(TAG, "Card UID: %02X:%02X:%02X:%02X -> OPEN BARRIER",
                         uid[0], uid[1], uid[2], uid[3]);
                last_uid = uid;
                show_open_screen(oled, uid);

                if (barrier.open() != ESP_OK) {
                    ESP_LOGE(TAG, "Failed to open barrier");
                }
            } else if (uid != last_uid) {
                ESP_LOGI(TAG, "New Card UID: %02X:%02X:%02X:%02X",
                         uid[0], uid[1], uid[2], uid[3]);
                last_uid = uid;
                show_open_screen(oled, uid);
            }
        } else if (err == ESP_ERR_NOT_FOUND) {
            if (barrier.is_open() && (now_ms - last_scan_ms >= BARRIER_HOLD_MS)) {
                ESP_LOGI(TAG, "Timeout -> CLOSE BARRIER");
                oled.print_line(2, "BARRIER: CLOSING...");

                if (barrier.close() != ESP_OK) {
                    ESP_LOGE(TAG, "Failed to close barrier");
                }

                show_idle_screen(oled);
                last_uid.fill(0);
            }
        } else {
            ESP_LOGW(TAG, "RC522 read error: %s", esp_err_to_name(err));
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}