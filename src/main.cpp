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
#include "mqtt_dashboard.hpp"
#include "relay_ctrl.hpp"
#include "rfid_rc522.hpp"
#include "servo_barrier.hpp"

namespace {

constexpr const char* TAG = "MAIN";

// ====== CẤU HÌNH MẠNG LAN & MQTT ======
constexpr const char* WIFI_SSID = "Hust";
constexpr const char* WIFI_PASS = "66668888@";
constexpr const char* MQTT_BROKER_URI = "mqtt://192.168.1.134:1883";  // Đổi thành IP LAN máy chạy Mosquitto
constexpr uint16_t DASHBOARD_WEB_PORT = 8000;
constexpr const char* MQTT_TOPIC_PREFIX = "smart_parking/gate1";
constexpr uint8_t TOTAL_PARKING_SLOTS = 6;

constexpr uint32_t IR_DEBOUNCE_MS = 50;
constexpr int64_t CLOSE_DELAY_MS = 1000;      // Đợi 1s sau khi xe qua hẳn mới đóng
constexpr int64_t NO_PASS_TIMEOUT_MS = 8000;  // Tự đóng nếu quẹt thẻ mà xe không đi qua
constexpr int64_t RFID_POLL_INTERVAL_MS = 100;
constexpr int64_t SAME_CARD_COOLDOWN_MS = 1500;  // Tránh nhận đúp cùng 1 thẻ ngay sau khi đóng barie
constexpr uint32_t LOOP_DELAY_MS = 20;

enum class GateState : uint8_t {
    IDLE,
    WAIT_CAR_PASS,
    CAR_PASSING,
    WAIT_CLOSE_DELAY,
};

enum class GateAction : uint8_t {
    NONE,
    ENTRY,
    EXIT,
    MANUAL,
};

struct ParkedTracker {
    static constexpr size_t MAX_PARKED = 32;
    std::array<std::array<uint8_t, 4>, MAX_PARKED> uids{};
    std::array<bool, MAX_PARKED> active{};

    bool is_inside(const std::array<uint8_t, 4>& uid) const {
        for (size_t i = 0; i < MAX_PARKED; ++i) {
            if (active[i] && uids[i] == uid) {
                return true;
            }
        }
        return false;
    }

    bool mark_entered(const std::array<uint8_t, 4>& uid) {
        if (is_inside(uid)) {
            return false;
        }
        for (size_t i = 0; i < MAX_PARKED; ++i) {
            if (!active[i]) {
                uids[i] = uid;
                active[i] = true;
                return true;
            }
        }
        return false;
    }

    bool mark_exited(const std::array<uint8_t, 4>& uid) {
        for (size_t i = 0; i < MAX_PARKED; ++i) {
            if (active[i] && uids[i] == uid) {
                active[i] = false;
                uids[i].fill(0);
                return true;
            }
        }
        return false;
    }

    void clear() {
        active.fill(false);
    }
};

void show_idle_screen(LCDI2C& oled,
                      bool car_at_entry,
                      bool car_at_exit,
                      uint8_t free_slots,
                      uint8_t total_slots) {
    char slot_buf[22];
    std::snprintf(slot_buf, sizeof(slot_buf), "SLOTS: %u/%u FREE",
                  static_cast<unsigned>(free_slots), static_cast<unsigned>(total_slots));

    const char* status_line = "BARRIER: CLOSED";
    if (car_at_entry && car_at_exit) {
        status_line = "CAR DETECTED: IN/OUT";
    } else if (car_at_entry) {
        status_line = "CAR DETECTED: IN!";
    } else if (car_at_exit) {
        status_line = "CAR DETECTED: OUT!";
    }

    oled.print_line(0, "SMART PARKING");
    oled.print_line(2, status_line);
    oled.print_line(4, free_slots == 0 ? "PARKING FULL!" : "SCAN RFID CARD...");
    oled.print_line(6, slot_buf);
}

void show_open_screen(LCDI2C& oled,
                      const std::array<uint8_t, 4>& uid,
                      const char* status_line) {
    char uid_buf[22];
    if (uid == std::array<uint8_t, 4>{0, 0, 0, 0}) {
        std::snprintf(uid_buf, sizeof(uid_buf), "UID: REMOTE");
    } else {
        std::snprintf(uid_buf, sizeof(uid_buf), "UID: %02X:%02X:%02X:%02X",
                      uid[0], uid[1], uid[2], uid[3]);
    }

    oled.print_line(0, "SMART PARKING");
    oled.print_line(2, "BARRIER: OPEN");
    oled.print_line(4, status_line);
    oled.print_line(6, uid_buf);
}

void close_and_reset(ServoBarrier& barrier,
                     RelayCtrl& relay,
                     LCDI2C& oled,
                     MqttDashboard& dashboard,
                     bool car_at_entry,
                     bool car_at_exit,
                     std::array<uint8_t, 4>& last_uid,
                     GateState& state,
                     GateAction& action,
                     const char* event_name,
                     const char* event_note) {
    oled.print_line(2, "BARRIER: CLOSING...");
    if (barrier.close() != ESP_OK) {
        ESP_LOGE(TAG, "Failed to close barrier");
    }
    if (relay.off() != ESP_OK) {
        ESP_LOGE(TAG, "Failed to turn relay off");
    }

    if (last_uid == std::array<uint8_t, 4>{0, 0, 0, 0}) {
        dashboard.publish_event(event_name, "---", event_note);
    } else {
        dashboard.publish_event(event_name, last_uid, event_note);
    }

    last_uid.fill(0);
    state = GateState::IDLE;
    action = GateAction::NONE;
    dashboard.set_barrier_state(false, "IDLE");

    const ParkingStatus st = dashboard.get_status();
    const uint8_t free_slots =
        (st.total_slots >= st.occupied_slots) ? (st.total_slots - st.occupied_slots) : 0;
    show_idle_screen(oled, car_at_entry, car_at_exit, free_slots, st.total_slots);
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

    // 5. Khởi tạo Relay điều khiển đèn / thiết bị làn xe (IN1=GPIO26, Active-LOW)
    RelayCtrl relay(GPIO_NUM_26, true);
    err = relay.init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Relay init failed: %s", esp_err_to_name(err));
        oled.print_line(2, "RELAY INIT FAILED!");
        return;
    }

    // 6. Khởi tạo MQTT Dashboard (mạng LAN)
    MqttDashboardConfig dash_cfg{};
    dash_cfg.manage_wifi = true;
    dash_cfg.wifi_ssid = WIFI_SSID;
    dash_cfg.wifi_password = WIFI_PASS;
    dash_cfg.broker_uri = MQTT_BROKER_URI;
    dash_cfg.dashboard_web_port = DASHBOARD_WEB_PORT;
    dash_cfg.topic_prefix = MQTT_TOPIC_PREFIX;
    dash_cfg.total_slots = TOTAL_PARKING_SLOTS;
    dash_cfg.require_whitelist = false;

    static MqttDashboard dashboard(dash_cfg);
    err = dashboard.init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "MQTT Dashboard init failed (%s) - running offline mode", esp_err_to_name(err));
    } else {
        char dash_url[80]{};
        dashboard.get_dashboard_url(dash_url, sizeof(dash_url));
        ESP_LOGI(TAG, ">>> Truy cap Dashboard LAN tai: %s", dash_url);
    }

    // 6. Vào trạng thái chờ
    GateState state = GateState::IDLE;
    GateAction action = GateAction::NONE;
    ParkedTracker parked{};
    bool exit_wait_before_only = false;
    bool opened_with_before = false;
    bool prev_before_car = ir_before.is_detected();
    bool prev_after_car = ir_after.is_detected();
    uint8_t prev_occupied = 0;
    std::array<uint8_t, 4> last_uid{};
    std::array<uint8_t, 4> cooldown_uid{};
    int64_t cooldown_until_ms = 0;
    int64_t open_start_ms = 0;
    int64_t clear_start_ms = 0;
    int64_t last_rfid_poll_ms = 0;

    dashboard.set_ir_state(prev_before_car, prev_after_car);
    dashboard.set_barrier_state(false, "IDLE");
    show_idle_screen(oled, prev_before_car, prev_after_car, TOTAL_PARKING_SLOTS, TOTAL_PARKING_SLOTS);
    ESP_LOGI(TAG, "System ready. Waiting for car / RFID card / MQTT command...");

    while (true) {
        bool before_car = false;
        bool after_car = false;
        ir_before.update(&before_car);
        ir_after.update(&after_car);

        dashboard.set_ir_state(before_car, after_car);

        const bool any_car = before_car || after_car;
        const int64_t now_ms = esp_timer_get_time() / 1000;

        // Xử lý lệnh điều khiển barie từ xa gửi từ MQTT Dashboard
        bool manual_open = false;
        if (dashboard.take_pending_command(&manual_open)) {
            if (manual_open && !barrier.is_open()) {
                ESP_LOGI(TAG, "MQTT CMD -> OPEN BARRIER");
                last_uid.fill(0);
                show_open_screen(oled, last_uid, "REMOTE OPEN...");
                if (barrier.open() == ESP_OK) {
                    if (relay.on() != ESP_OK) {
                        ESP_LOGW(TAG, "Failed to turn relay on (remote)");
                    }
                    open_start_ms = now_ms;
                    state = GateState::WAIT_CAR_PASS;
                    action = GateAction::MANUAL;
                    exit_wait_before_only = false;
                    opened_with_before = before_car;
                    dashboard.set_barrier_state(true, "WAIT_CAR_PASS");
                } else {
                    ESP_LOGE(TAG, "Failed to open barrier (remote)");
                }
            } else if (!manual_open && barrier.is_open()) {
                ESP_LOGI(TAG, "MQTT CMD -> CLOSE BARRIER");
                close_and_reset(barrier, relay, oled, dashboard, before_car, after_car, last_uid, state, action,
                                "MANUAL_CLOSE", "Dong barie tu MQTT Dashboard");
                prev_before_car = before_car;
                prev_after_car = after_car;
            }
        }

        const ParkingStatus cur_status = dashboard.get_status();
        const uint8_t free_slots = (cur_status.total_slots >= cur_status.occupied_slots)
                                       ? (cur_status.total_slots - cur_status.occupied_slots)
                                       : 0;

        // Nếu người dùng bấm Reset 0 từ Dashboard -> xóa danh sách thẻ đang đỗ để đồng bộ
        if (cur_status.occupied_slots == 0 && prev_occupied > 0 && state == GateState::IDLE) {
            parked.clear();
            ESP_LOGI(TAG, "Occupied reset to 0 -> cleared parked card list");
        }

        switch (state) {
            case GateState::IDLE: {
                if (before_car != prev_before_car || after_car != prev_after_car ||
                    cur_status.occupied_slots != prev_occupied) {
                    prev_before_car = before_car;
                    prev_after_car = after_car;
                    prev_occupied = cur_status.occupied_slots;
                    show_idle_screen(oled, before_car, after_car, free_slots, cur_status.total_slots);
                    ESP_LOGI(TAG, "IR_BEFORE: %s | IR_AFTER: %s | Free slots: %u/%u",
                             before_car ? "CAR DETECTED" : "CLEAR",
                             after_car ? "CAR DETECTED" : "CLEAR",
                             static_cast<unsigned>(free_slots),
                             static_cast<unsigned>(cur_status.total_slots));
                }

                if ((now_ms - last_rfid_poll_ms) >= RFID_POLL_INTERVAL_MS) {
                    last_rfid_poll_ms = now_ms;
                    std::array<uint8_t, 4> uid{};
                    err = rfid.read_uid(uid);

                    if (err == ESP_OK) {
                        if (uid == cooldown_uid && now_ms < cooldown_until_ms) {
                            break;
                        }

                        dashboard.set_last_uid(uid);
                        const bool is_exit = parked.is_inside(uid);

                        if (!is_exit && !dashboard.is_card_authorized(uid)) {
                            ESP_LOGW(TAG, "Card UID %02X:%02X:%02X:%02X DENIED (not in whitelist)",
                                     uid[0], uid[1], uid[2], uid[3]);
                            oled.print_line(4, "CARD DENIED!");
                            dashboard.publish_event("CARD_DENIED", uid, "The chua co trong Whitelist");
                            vTaskDelay(pdMS_TO_TICKS(800));
                            show_idle_screen(oled, before_car, after_car, free_slots, cur_status.total_slots);
                        } else if (!is_exit && free_slots == 0) {
                            ESP_LOGW(TAG, "Parking FULL -> reject entry");
                            oled.print_line(4, "PARKING FULL!");
                            dashboard.publish_event("PARKING_FULL", uid, "Bai het cho trong");
                            vTaskDelay(pdMS_TO_TICKS(800));
                            show_idle_screen(oled, before_car, after_car, free_slots, cur_status.total_slots);
                        } else {
                            ESP_LOGI(TAG, "Card UID: %02X:%02X:%02X:%02X -> %s OPEN BARRIER",
                                     uid[0], uid[1], uid[2], uid[3], is_exit ? "EXIT" : "ENTRY");
                            last_uid = uid;
                            show_open_screen(oled, uid, is_exit ? "EXIT - GOODBYE!" : "PLEASE ENTER...");

                            if (barrier.open() == ESP_OK) {
                                if (relay.on() != ESP_OK) {
                                    ESP_LOGW(TAG, "Failed to turn relay on");
                                }
                                open_start_ms = now_ms;
                                state = GateState::WAIT_CAR_PASS;
                                action = is_exit ? GateAction::EXIT : GateAction::ENTRY;
                                exit_wait_before_only = is_exit && after_car && !before_car;
                                opened_with_before = before_car;
                                dashboard.set_barrier_state(true, "WAIT_CAR_PASS");
                                dashboard.publish_event(
                                    is_exit ? "CARD_EXIT_OPEN" : "CARD_ENTRY_OPEN",
                                    uid,
                                    is_exit ? "Quet the ra - mo barie" : "Quet the vao - mo barie");
                            } else {
                                ESP_LOGE(TAG, "Failed to open barrier");
                                show_idle_screen(oled, before_car, after_car, free_slots, cur_status.total_slots);
                            }
                        }
                    } else if (err != ESP_ERR_NOT_FOUND) {
                        ESP_LOGW(TAG, "RC522 read error: %s", esp_err_to_name(err));
                    }
                }
                break;
            }

            case GateState::WAIT_CAR_PASS: {
                bool car_entered_gate = false;
                if (action == GateAction::EXIT) {
                    // Nếu xe đến từ trong bãi (IR_AFTER) -> chờ đi qua IR_BEFORE;
                    // ngược lại hỗ trợ cả 2 chiều cảm biến khi test 1 đầu đọc.
                    car_entered_gate = exit_wait_before_only
                                           ? before_car
                                           : (after_car || (!opened_with_before && before_car));
                } else {
                    car_entered_gate = after_car;
                }

                if (car_entered_gate) {
                    ESP_LOGI(TAG, "Car passing gate (%s)",
                             action == GateAction::EXIT ? "EXIT" : "ENTRY");
                    show_open_screen(oled, last_uid,
                                     action == GateAction::EXIT ? "CAR EXITING..." : "CAR PASSING...");
                    state = GateState::CAR_PASSING;
                    dashboard.set_barrier_state(true, "CAR_PASSING");
                } else if (!any_car && (now_ms - open_start_ms >= NO_PASS_TIMEOUT_MS)) {
                    ESP_LOGI(TAG, "No car passed (timeout) -> CLOSE BARRIER");
                    close_and_reset(barrier, relay, oled, dashboard, before_car, after_car, last_uid, state, action,
                                    "TIMEOUT_CLOSE", "Khong co xe qua - tu dong");
                    prev_before_car = before_car;
                    prev_after_car = after_car;
                }
                break;
            }

            case GateState::CAR_PASSING: {
                if (!any_car) {
                    ESP_LOGI(TAG, "Car cleared both IRs -> wait %lld ms to close",
                             static_cast<long long>(CLOSE_DELAY_MS));
                    clear_start_ms = now_ms;
                    state = GateState::WAIT_CLOSE_DELAY;
                    dashboard.set_barrier_state(true, "WAIT_CLOSE_DELAY");
                }
                break;
            }

            case GateState::WAIT_CLOSE_DELAY: {
                if (any_car) {
                    ESP_LOGW(TAG, "Object detected again -> hold barrier open");
                    state = GateState::CAR_PASSING;
                    dashboard.set_barrier_state(true, "CAR_PASSING");
                } else if ((now_ms - clear_start_ms) >= CLOSE_DELAY_MS) {
                    ESP_LOGI(TAG, "Safe to close -> CLOSE BARRIER");
                    const char* close_evt = "BARRIER_CLOSED";
                    const char* close_note = "Dong barie";

                    if (action == GateAction::ENTRY) {
                        if (parked.mark_entered(last_uid)) {
                            dashboard.increment_occupied();
                        }
                        cooldown_uid = last_uid;
                        cooldown_until_ms = now_ms + SAME_CARD_COOLDOWN_MS;
                        close_evt = "CAR_ENTERED";
                        close_note = "Xe da vao bai - giam 1 cho trong";
                    } else if (action == GateAction::EXIT) {
                        if (parked.mark_exited(last_uid)) {
                            dashboard.decrement_occupied();
                        }
                        cooldown_uid = last_uid;
                        cooldown_until_ms = now_ms + SAME_CARD_COOLDOWN_MS;
                        close_evt = "CAR_EXITED";
                        close_note = "Xe da ra khoi bai - tra lai 1 cho trong";
                    }

                    close_and_reset(barrier, relay, oled, dashboard, before_car, after_car, last_uid, state, action,
                                    close_evt, close_note);
                    prev_before_car = before_car;
                    prev_after_car = after_car;
                    prev_occupied = dashboard.get_status().occupied_slots;
                }
                break;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(LOOP_DELAY_MS));
    }
}
