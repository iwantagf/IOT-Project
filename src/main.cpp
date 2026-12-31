#include <array>
#include <cstdint>
#include <cstdio>

#include "dht22.hpp"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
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
constexpr const char* MQTT_BROKER_URI = "mqtt://192.168.1.134:1883";  // IP LAN máy chạy Mosquitto chính
constexpr const char* MQTT_BACKUP_BROKER_URI = "";                    // IP Broker dự phòng (để "" nếu không dùng)
constexpr const char* MQTT_USERNAME = "esp32";                        // Tài khoản Mosquitto riêng cho ESP32
constexpr const char* MQTT_PASSWORD = "Esp32#Park2026!";              // Khớp với components/mqtt_dashboard/broker/passwd
constexpr uint16_t DASHBOARD_WEB_PORT = 8000;
constexpr const char* MQTT_TOPIC_PREFIX = "smart_parking/gate1";
constexpr uint8_t TOTAL_PARKING_SLOTS = 6;

constexpr gpio_num_t PIN_DHT22 = GPIO_NUM_32;
constexpr gpio_num_t PIN_BTN_GATE = GPIO_NUM_33;  // Nút cứng bảo vệ: Mở / Đóng barie trực tiếp (nối GND)
constexpr gpio_num_t PIN_BTN_SLOT = GPIO_NUM_4;   // Nút cứng bảo vệ: Bấm ngắn (-1 xe) / Giữ >=1.5s (Reset 0)
constexpr float FIRE_TEMP_THRESHOLD_C = 50.0f;
constexpr uint32_t IR_DEBOUNCE_MS = 50;
constexpr int64_t BTN_DEBOUNCE_MS = 50;
constexpr int64_t BTN_LONG_PRESS_MS = 1500;
constexpr int64_t ENROLL_HOLD_MS = 5000;          // Giữ nút + dí thẻ đủ 5s để thêm vào Whitelist
constexpr int64_t ENROLL_CARD_GRACE_MS = 450;     // Cho phép rung tay hụt 1-2 nhịp đọc RC522
constexpr int64_t DHT_POLL_INTERVAL_MS = 3000;
constexpr int64_t RESERVE_CHECK_INTERVAL_MS = 5000;
constexpr int64_t LOCKOUT_DURATION_MS = 10000;
constexpr uint8_t MAX_CONSECUTIVE_DENIED = 5;
constexpr uint32_t RELAY_DENIED_PULSE_MS = 180;
constexpr uint32_t RELAY_DENIED_GAP_MS = 120;
constexpr int RELAY_DENIED_PULSES = 3;
constexpr uint32_t RELAY_FULL_PULSE_MS = 350;
constexpr uint32_t RELAY_FULL_GAP_MS = 180;
constexpr int RELAY_FULL_PULSES = 2;
constexpr int64_t FULL_ALERT_COOLDOWN_MS = 5000;  // Tránh lặp còi liên tục khi xe đứng chờ trước IR lúc bãi đầy
constexpr uint32_t DEFAULT_CLOSE_DELAY_MS = 1000;      // Đợi 1s sau khi xe qua hẳn mới đóng
constexpr uint32_t DEFAULT_NO_PASS_TIMEOUT_MS = 8000;  // Tự đóng nếu quẹt thẻ mà xe không đi qua
constexpr int64_t RFID_POLL_INTERVAL_MS = 100;
constexpr int64_t SAME_CARD_COOLDOWN_MS = 1500;  // Tránh nhận đúp cùng 1 thẻ ngay sau khi đóng barie
constexpr uint32_t LOOP_DELAY_MS = 20;

enum class GateState : uint8_t {
    IDLE,
    WAIT_CAR_PASS,
    CAR_PASSING,
    WAIT_CLOSE_DELAY,
    FIRE_EMERGENCY,
};

enum class GateAction : uint8_t {
    NONE,
    ENTRY,
    EXIT,
    MANUAL,
};

struct GuardButton {
    gpio_num_t pin = GPIO_NUM_NC;
    bool stable_pressed = false;
    bool last_raw = false;
    bool long_fired = false;
    int64_t last_change_ms = 0;
    int64_t press_start_ms = 0;

    enum class Event : uint8_t { NONE, SHORT_PRESS, LONG_PRESS };

    esp_err_t init(gpio_num_t gpio) {
        pin = gpio;
        gpio_config_t cfg{};
        cfg.pin_bit_mask = (1ULL << static_cast<uint32_t>(pin));
        cfg.mode = GPIO_MODE_INPUT;
        cfg.pull_up_en = GPIO_PULLUP_ENABLE;
        cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        cfg.intr_type = GPIO_INTR_DISABLE;
        return gpio_config(&cfg);
    }

    bool is_pressed() const { return stable_pressed; }
    void suppress_release() { long_fired = true; }

    Event poll(int64_t now_ms) {
        const bool raw = (gpio_get_level(pin) == 0);
        if (raw != last_raw) {
            last_raw = raw;
            last_change_ms = now_ms;
        }
        if ((now_ms - last_change_ms) < BTN_DEBOUNCE_MS) {
            return Event::NONE;
        }
        if (raw != stable_pressed) {
            stable_pressed = raw;
            if (stable_pressed) {
                press_start_ms = now_ms;
                long_fired = false;
            } else if (!long_fired) {
                return Event::SHORT_PRESS;
            }
        } else if (stable_pressed && !long_fired && (now_ms - press_start_ms) >= BTN_LONG_PRESS_MS) {
            long_fired = true;
            return Event::LONG_PRESS;
        }
        return Event::NONE;
    }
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
                      uint8_t total_slots,
                      GateOperatingMode mode,
                      bool mqtt_online) {
    char slot_buf[22];
    std::snprintf(slot_buf, sizeof(slot_buf), "SLOTS: %u/%u FREE",
                  static_cast<unsigned>(free_slots), static_cast<unsigned>(total_slots));

    const char* line2 = "BARRIER: CLOSED";
    const char* line4 = (free_slots == 0) ? "PARKING FULL!" : "SCAN RFID CARD...";

    if (mode == GateOperatingMode::HOLD_OPEN) {
        line2 = "MODE: HOLD OPEN";
        line4 = "FREE PASS ACTIVE";
    } else if (mode == GateOperatingMode::LOCKED) {
        line2 = "MODE: GATE LOCKED";
        line4 = "MAINTENANCE MODE";
    } else if (car_at_entry && car_at_exit) {
        line2 = "CAR DETECTED: IN/OUT";
    } else if (car_at_entry) {
        line2 = "CAR DETECTED: IN!";
    } else if (car_at_exit) {
        line2 = "CAR DETECTED: OUT!";
    }

    oled.print_line(0, mqtt_online ? "SMART PARKING" : "SMART PARKING - OFF");
    oled.print_line(2, line2);
    oled.print_line(4, line4);
    oled.print_line(6, slot_buf);
}

void show_open_screen(LCDI2C& oled,
                      const std::array<uint8_t, 4>& uid,
                      const char* status_line,
                      bool mqtt_online) {
    char uid_buf[22];
    if (uid == std::array<uint8_t, 4>{0, 0, 0, 0}) {
        std::snprintf(uid_buf, sizeof(uid_buf), "UID: REMOTE");
    } else {
        std::snprintf(uid_buf, sizeof(uid_buf), "UID: %02X:%02X:%02X:%02X",
                      uid[0], uid[1], uid[2], uid[3]);
    }

    oled.print_line(0, mqtt_online ? "SMART PARKING" : "SMART PARKING - OFF");
    oled.print_line(2, "BARRIER: OPEN");
    oled.print_line(4, status_line);
    oled.print_line(6, uid_buf);
}

void show_fire_screen(LCDI2C& oled, float temp_c) {
    char temp_buf[22];
    std::snprintf(temp_buf, sizeof(temp_buf), "TEMP: %.1f C!", static_cast<double>(temp_c));
    oled.print_line(0, "!! FIRE ALERT !!");
    oled.print_line(2, "BARRIER: OPEN");
    oled.print_line(4, "EVACUATE NOW!");
    oled.print_line(6, temp_buf);
}

void show_enroll_prompt(LCDI2C& oled) {
    oled.print_line(0, "ENROLL WHITELIST");
    oled.print_line(2, "TAP & HOLD CARD");
    oled.print_line(4, "HOLD FOR 5 SEC...");
    oled.print_line(6, "RELEASE TO EXIT");
}

void show_enroll_progress(LCDI2C& oled,
                          const std::array<uint8_t, 4>& uid,
                          int64_t elapsed_ms) {
    char uid_buf[22];
    char prog_buf[22];
    std::snprintf(uid_buf, sizeof(uid_buf), "UID: %02X:%02X:%02X:%02X",
                  uid[0], uid[1], uid[2], uid[3]);
    const float sec = static_cast<float>(elapsed_ms) / 1000.0f;
    std::snprintf(prog_buf, sizeof(prog_buf), "HOLD: %.1f / 5.0s", static_cast<double>(sec));

    oled.print_line(0, "ENROLL WHITELIST");
    oled.print_line(2, "KEEP HOLDING...");
    oled.print_line(4, uid_buf);
    oled.print_line(6, prog_buf);
}

void show_enroll_done(LCDI2C& oled,
                      const std::array<uint8_t, 4>& uid,
                      bool ok) {
    char uid_buf[22];
    std::snprintf(uid_buf, sizeof(uid_buf), "UID: %02X:%02X:%02X:%02X",
                  uid[0], uid[1], uid[2], uid[3]);
    oled.print_line(0, ok ? "ENROLL SUCCESS!" : "ENROLL FAILED!");
    oled.print_line(2, ok ? "ADDED WHITELIST" : "LIST FULL / ERR");
    oled.print_line(4, uid_buf);
    oled.print_line(6, ok ? "PIN: 1234 (NVS)" : "RELEASE BUTTON");
}

void signal_relay_pattern(RelayCtrl& alert_relay, int pulses, uint32_t on_ms, uint32_t off_ms) {
    for (int i = 0; i < pulses; ++i) {
        if (alert_relay.pulse(on_ms) != ESP_OK) {
            ESP_LOGW(TAG, "Failed to pulse alert relay");
            break;
        }
        if (i + 1 < pulses) {
            vTaskDelay(pdMS_TO_TICKS(off_ms));
        }
    }
    alert_relay.off();
}

void signal_card_denied(RelayCtrl& alert_relay) {
    signal_relay_pattern(alert_relay, RELAY_DENIED_PULSES, RELAY_DENIED_PULSE_MS, RELAY_DENIED_GAP_MS);
}

void signal_parking_full(RelayCtrl& alert_relay) {
    signal_relay_pattern(alert_relay, RELAY_FULL_PULSES, RELAY_FULL_PULSE_MS, RELAY_FULL_GAP_MS);
}

void close_and_reset(ServoBarrier& barrier,
                     RelayCtrl& relay,
                     RelayCtrl& alert_relay,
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
    dashboard.set_relay_state(relay.is_on(), alert_relay.is_on());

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
    show_idle_screen(oled,
                     car_at_entry,
                     car_at_exit,
                     free_slots,
                     st.total_slots,
                     st.gate_mode,
                     dashboard.is_mqtt_connected());
}

}  // namespace

extern "C" void app_main(void) {
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_task_wdt_add(nullptr);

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

    // 5. Khởi tạo Module 2 Relay (IN1=GPIO26: đèn làn xe, IN2=GPIO27: báo lỗi, Active-LOW)
    RelayCtrl relay(GPIO_NUM_26, true);
    RelayCtrl alert_relay(GPIO_NUM_27, true);
    err = relay.init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Relay IN1 (GPIO26) init failed: %s", esp_err_to_name(err));
        oled.print_line(2, "RELAY INIT FAILED!");
        return;
    }
    err = alert_relay.init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Relay IN2 (GPIO27) init failed: %s", esp_err_to_name(err));
        oled.print_line(2, "RELAY2 INIT FAIL!");
        return;
    }

    // 5b. Khởi tạo DHT22 (GPIO32 - cảnh báo cháy) & 2 nút cứng cho người trông xe (GPIO33, GPIO4)
    Dht22Sensor dht22(PIN_DHT22, FIRE_TEMP_THRESHOLD_C);
    const bool dht_enabled = (dht22.init() == ESP_OK);
    if (!dht_enabled) {
        ESP_LOGW(TAG, "DHT22 init failed on GPIO%d - fire monitor disabled",
                 static_cast<int>(PIN_DHT22));
    }

    GuardButton btn_gate{};
    GuardButton btn_slot{};
    btn_gate.init(PIN_BTN_GATE);
    btn_slot.init(PIN_BTN_SLOT);

    // 6. Khởi tạo MQTT Dashboard (mạng LAN + NVS Persistence + Fail-Safe)
    MqttDashboardConfig dash_cfg{};
    dash_cfg.manage_wifi = true;
    dash_cfg.wifi_ssid = WIFI_SSID;
    dash_cfg.wifi_password = WIFI_PASS;
    dash_cfg.broker_uri = MQTT_BROKER_URI;
    dash_cfg.backup_broker_uri = MQTT_BACKUP_BROKER_URI;
    dash_cfg.username = MQTT_USERNAME;
    dash_cfg.password = MQTT_PASSWORD;
    dash_cfg.dashboard_web_port = DASHBOARD_WEB_PORT;
    dash_cfg.topic_prefix = MQTT_TOPIC_PREFIX;
    dash_cfg.total_slots = TOTAL_PARKING_SLOTS;
    dash_cfg.require_whitelist = false;
    dash_cfg.close_delay_ms = DEFAULT_CLOSE_DELAY_MS;
    dash_cfg.no_pass_timeout_ms = DEFAULT_NO_PASS_TIMEOUT_MS;
    dash_cfg.enable_nvs_persistence = true;

    static MqttDashboard dashboard(dash_cfg);
    err = dashboard.init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "MQTT Dashboard init failed (%s) - running offline mode", esp_err_to_name(err));
    } else {
        char dash_url[80]{};
        dashboard.get_dashboard_url(dash_url, sizeof(dash_url));
        ESP_LOGI(TAG, ">>> Truy cap Dashboard LAN tai: %s", dash_url);
    }

    // 7. Vào trạng thái chờ (khôi phục cấu hình bền vững từ NVS nếu có)
    GateState state = GateState::IDLE;
    GateAction action = GateAction::NONE;
    ParkedTracker parked{};
    bool prev_before_car = ir_before.is_detected();
    bool prev_after_car = ir_after.is_detected();

    ParkingStatus init_st = dashboard.get_status();
    uint8_t prev_occupied = init_st.occupied_slots;
    uint8_t prev_total_slots = init_st.total_slots;
    GateOperatingMode prev_gate_mode = init_st.gate_mode;
    bool prev_mqtt_online = dashboard.is_mqtt_connected();

    std::array<uint8_t, 4> last_uid{};
    std::array<uint8_t, 4> cooldown_uid{};
    int64_t cooldown_until_ms = 0;
    int64_t lockout_until_ms = 0;
    uint8_t consecutive_denied = 0;
    uint8_t consecutive_rfid_err = 0;
    int64_t full_alert_until_ms = 0;
    int64_t open_start_ms = 0;
    int64_t clear_start_ms = 0;
    int64_t last_rfid_poll_ms = 0;
    int64_t last_dht_poll_ms = 0;
    int64_t last_dht_log_ms = 0;
    uint8_t dht_fail_streak = 0;
    int64_t last_reserve_check_ms = 0;

    // Trạng thái học thẻ nhanh (giữ BTN_GATE + dí thẻ 5s -> tự thêm vào Whitelist NVS)
    bool enroll_screen_shown = false;
    bool enroll_active = false;
    bool enroll_done = false;
    std::array<uint8_t, 4> enroll_uid{};
    int64_t enroll_start_ms = 0;
    int64_t enroll_last_seen_ms = 0;
    int64_t enroll_last_draw_ms = 0;

    // Nếu trước khi mất điện đang ở chế độ HOLD_OPEN -> mở lại barie ngay
    if (init_st.gate_mode == GateOperatingMode::HOLD_OPEN) {
        if (barrier.open() == ESP_OK) {
            relay.on();
            dashboard.set_barrier_state(true, "HOLD_OPEN");
        }
    } else {
        dashboard.set_barrier_state(false, "IDLE");
    }

    dashboard.set_ir_state(prev_before_car, prev_after_car);
    dashboard.set_relay_state(relay.is_on(), alert_relay.is_on());

    const uint8_t init_free = (init_st.total_slots >= init_st.occupied_slots)
                                  ? (init_st.total_slots - init_st.occupied_slots)
                                  : 0;
    show_idle_screen(oled,
                     prev_before_car,
                     prev_after_car,
                     init_free,
                     init_st.total_slots,
                     init_st.gate_mode,
                     prev_mqtt_online);
    ESP_LOGI(TAG, "System ready. Waiting for car / RFID card / MQTT command...");

    while (true) {
        esp_task_wdt_reset();
        dashboard.poll_maintenance();

        bool before_car = false;
        bool after_car = false;
        ir_before.update(&before_car);
        ir_after.update(&after_car);

        dashboard.set_ir_state(before_car, after_car);
        dashboard.set_relay_state(relay.is_on(), alert_relay.is_on());

        const bool any_car = before_car || after_car;
        const int64_t now_ms = esp_timer_get_time() / 1000;
        const bool mqtt_online = dashboard.is_mqtt_connected();

        // Nút nhấn cứng trực tiếp cho người trông xe (hoạt động cả khi mất mạng/server sập)
        bool hw_enrolling_hold = false;
        if (state != GateState::FIRE_EMERGENCY) {
            const auto gate_evt = btn_gate.poll(now_ms);

            // 1. Giữ nút BTN_GATE (GPIO33) + dí thẻ RFID đủ 5s -> tự thêm thẻ vào Whitelist (NVS)
            if (state == GateState::IDLE && btn_gate.is_pressed()) {
                hw_enrolling_hold = true;

                if (gate_evt == GuardButton::Event::LONG_PRESS && !enroll_active && !enroll_done) {
                    enroll_screen_shown = true;
                    show_enroll_prompt(oled);
                    ESP_LOGI(TAG, "ENROLL MODE: Hold RFID card for 5s to add to whitelist...");
                }

                if (!enroll_done && (now_ms - last_rfid_poll_ms) >= RFID_POLL_INTERVAL_MS) {
                    last_rfid_poll_ms = now_ms;
                    std::array<uint8_t, 4> uid{};
                    const esp_err_t rerr = rfid.read_uid(uid);

                    if (rerr == ESP_OK) {
                        btn_gate.suppress_release();
                        enroll_screen_shown = true;
                        if (!enroll_active || uid != enroll_uid) {
                            enroll_active = true;
                            enroll_uid = uid;
                            enroll_start_ms = now_ms;
                            enroll_last_seen_ms = now_ms;
                            enroll_last_draw_ms = 0;
                            ESP_LOGI(TAG, "ENROLL: Detected card %02X:%02X:%02X:%02X, hold 5s...",
                                     uid[0], uid[1], uid[2], uid[3]);
                        } else {
                            enroll_last_seen_ms = now_ms;
                        }
                    }

                    if (enroll_active) {
                        if ((now_ms - enroll_last_seen_ms) > ENROLL_CARD_GRACE_MS) {
                            ESP_LOGW(TAG, "ENROLL: Card removed before 5s -> canceled");
                            enroll_active = false;
                            show_enroll_prompt(oled);
                        } else {
                            const int64_t elapsed_ms = now_ms - enroll_start_ms;
                            if (elapsed_ms >= ENROLL_HOLD_MS) {
                                enroll_done = true;
                                enroll_active = false;
                                const esp_err_t add_err = dashboard.add_card(enroll_uid, "HW_CARD", "1234");
                                const bool ok = (add_err == ESP_OK);
                                show_enroll_done(oled, enroll_uid, ok);
                                if (ok) {
                                    ESP_LOGI(TAG, "ENROLL SUCCESS -> Added %02X:%02X:%02X:%02X to Whitelist (NVS)",
                                             enroll_uid[0], enroll_uid[1], enroll_uid[2], enroll_uid[3]);
                                    dashboard.set_last_uid(enroll_uid);
                                    dashboard.publish_cards();
                                    dashboard.publish_event("CARD_ENROLLED_HW",
                                                            enroll_uid,
                                                            "Tu dong them vao Whitelist (giu nut + the 5s)");
                                    alert_relay.pulse(180);
                                    cooldown_uid = enroll_uid;
                                    cooldown_until_ms = (esp_timer_get_time() / 1000) + 2500;
                                } else {
                                    ESP_LOGE(TAG, "ENROLL FAILED: %s", esp_err_to_name(add_err));
                                }
                            } else if ((now_ms - enroll_last_draw_ms) >= 250) {
                                enroll_last_draw_ms = now_ms;
                                show_enroll_progress(oled, enroll_uid, elapsed_ms);
                            }
                        }
                    }
                }
            } else if (!btn_gate.is_pressed() && (enroll_screen_shown || enroll_active || enroll_done)) {
                // Đã thả nút sau khi thoát / hoàn tất chế độ học thẻ -> vẽ lại màn hình chờ
                enroll_screen_shown = false;
                enroll_active = false;
                enroll_done = false;
                const ParkingStatus st_idle = dashboard.get_status();
                const uint8_t used_idle = st_idle.occupied_slots + st_idle.reserved_slots;
                const uint8_t free_idle = (st_idle.total_slots >= used_idle)
                                              ? (st_idle.total_slots - used_idle)
                                              : 0;
                show_idle_screen(oled, before_car, after_car, free_idle,
                                 st_idle.total_slots, st_idle.gate_mode, mqtt_online);
            }

            // 2. Bấm ngắn nút BTN_GATE (< 1.5s, không dí thẻ) -> Mở / Đóng barie thủ công ngay
            if (gate_evt == GuardButton::Event::SHORT_PRESS) {
                if (!barrier.is_open()) {
                    ESP_LOGI(TAG, "GUARD HW BUTTON -> OPEN BARRIER");
                    last_uid.fill(0);
                    show_open_screen(oled, last_uid, "GUARD BTN OPEN", mqtt_online);
                    if (barrier.open() == ESP_OK) {
                        relay.on();
                        dashboard.set_relay_state(relay.is_on(), alert_relay.is_on());
                        open_start_ms = now_ms;
                        state = GateState::WAIT_CAR_PASS;
                        action = GateAction::MANUAL;
                        dashboard.set_barrier_state(true, "WAIT_CAR_PASS");
                        dashboard.publish_event("MANUAL_OPEN", "---", "Mo barie bang nut cung bao ve");
                    }
                } else {
                    ESP_LOGI(TAG, "GUARD HW BUTTON -> CLOSE BARRIER");
                    close_and_reset(barrier, relay, alert_relay, oled, dashboard, before_car, after_car,
                                    last_uid, state, action, "MANUAL_CLOSE",
                                    "Dong barie bang nut cung bao ve");
                    prev_before_car = before_car;
                    prev_after_car = after_car;
                }
            }

            const auto slot_evt = btn_slot.poll(now_ms);
            if (slot_evt == GuardButton::Event::SHORT_PRESS) {
                ESP_LOGI(TAG, "GUARD HW BUTTON -> DECREMENT OCCUPIED (-1)");
                dashboard.decrement_occupied();
                dashboard.publish_event("GUARD_SLOT_DEC", "---", "Bao ve bam nut tra 1 cho trong");
            } else if (slot_evt == GuardButton::Event::LONG_PRESS) {
                ESP_LOGI(TAG, "GUARD HW BUTTON (HOLD) -> RESET SLOTS TO 0");
                const ParkingStatus st_now = dashboard.get_status();
                dashboard.set_slots(0, st_now.total_slots);
                parked.clear();
                dashboard.clear_parked_cards();
                dashboard.publish_event("GUARD_SLOT_RESET", "---", "Bao ve dat lai bai trong (0 xe)");
            }
        }

        // Cảm biến nhiệt độ/độ ẩm DHT22: phát hiện cháy tự mở barie thoát hiểm + bật còi Relay IN2
        if (dht_enabled && (now_ms - last_dht_poll_ms) >= DHT_POLL_INTERVAL_MS) {
            last_dht_poll_ms = now_ms;
            Dht22Reading reading{};
            const esp_err_t dht_err = dht22.read(&reading);
            if (dht_err == ESP_OK && reading.valid) {
                dht_fail_streak = 0;
                dashboard.set_environment(reading.temperature_c, reading.humidity_pct,
                                          reading.fire_alert, true);
                if (last_dht_log_ms == 0 || (now_ms - last_dht_log_ms) >= 30000) {
                    last_dht_log_ms = now_ms;
                    ESP_LOGI(TAG, "DHT22 (GPIO%d): %.1f C, %.1f%% (fire=%d)",
                             static_cast<int>(PIN_DHT22),
                             static_cast<double>(reading.temperature_c),
                             static_cast<double>(reading.humidity_pct),
                             reading.fire_alert ? 1 : 0);
                }
                if (reading.fire_alert && state != GateState::FIRE_EMERGENCY) {
                    ESP_LOGE(TAG, "FIRE ALERT! Temp=%.1fC -> AUTO OPEN BARRIER!",
                             static_cast<double>(reading.temperature_c));
                    state = GateState::FIRE_EMERGENCY;
                    action = GateAction::NONE;
                    barrier.open();
                    relay.on();
                    alert_relay.on();
                    show_fire_screen(oled, reading.temperature_c);
                    dashboard.set_relay_state(relay.is_on(), alert_relay.is_on());
                    dashboard.set_barrier_state(true, "FIRE_EMERGENCY");
                    dashboard.publish_event("FIRE_ALERT", "---", "Phat hien chay DHT22 - mo barie khan cap");
                } else if (!reading.fire_alert && state == GateState::FIRE_EMERGENCY) {
                    ESP_LOGI(TAG, "Fire alert cleared -> returning to normal");
                    alert_relay.off();
                    close_and_reset(barrier, relay, alert_relay, oled, dashboard, before_car, after_car,
                                    last_uid, state, action, "FIRE_CLEARED",
                                    "Nhiet do an toan - dong barie");
                    prev_before_car = before_car;
                    prev_after_car = after_car;
                }
            } else {
                if (dht_fail_streak < 255) ++dht_fail_streak;
                if (dht_fail_streak == 3) {
                    dashboard.set_environment(0.0f, 0.0f, false, false);
                }
                if (dht_fail_streak == 1 || (now_ms - last_dht_log_ms) >= 15000) {
                    last_dht_log_ms = now_ms;
                    ESP_LOGW(TAG, "DHT22 read failed on GPIO%d: %s (streak=%u)",
                             static_cast<int>(PIN_DHT22), esp_err_to_name(dht_err),
                             static_cast<unsigned>(dht_fail_streak));
                }
            }
        }

        // Tự hủy các lượt đặt chỗ hết hạn (15 phút)
        if ((now_ms - last_reserve_check_ms) >= RESERVE_CHECK_INTERVAL_MS) {
            last_reserve_check_ms = now_ms;
            dashboard.expire_stale_reservations();
        }

        // Xử lý lệnh điều khiển Relay trực tiếp từ MQTT Dashboard
        RelayCommand relay_cmd{};
        if (dashboard.take_pending_relay_command(&relay_cmd)) {
            if (relay_cmd.action == RelayCommandAction::TEST_ALARM) {
                ESP_LOGI(TAG, "MQTT CMD -> TEST ALARM (Relay IN2)");
                dashboard.publish_event("RELAY_TEST_ALARM", "---", "Test coi/den bao loi (IN2)");
                signal_card_denied(alert_relay);
            } else {
                RelayCtrl& target = (relay_cmd.channel == 2) ? alert_relay : relay;
                esp_err_t rerr = ESP_OK;
                const char* act_name = "OFF";
                switch (relay_cmd.action) {
                    case RelayCommandAction::ON:
                        rerr = target.on();
                        act_name = "ON";
                        break;
                    case RelayCommandAction::OFF:
                        rerr = target.off();
                        act_name = "OFF";
                        break;
                    case RelayCommandAction::TOGGLE:
                        rerr = target.toggle();
                        act_name = target.is_on() ? "ON" : "OFF";
                        break;
                    case RelayCommandAction::PULSE:
                        rerr = target.pulse(relay_cmd.pulse_ms);
                        act_name = "PULSE";
                        break;
                    default:
                        break;
                }
                if (rerr != ESP_OK) {
                    ESP_LOGW(TAG, "Relay CH%u cmd failed: %s",
                             static_cast<unsigned>(relay_cmd.channel), esp_err_to_name(rerr));
                } else {
                    char note[64]{};
                    std::snprintf(note,
                                  sizeof(note),
                                  "Relay IN%u -> %s",
                                  static_cast<unsigned>(relay_cmd.channel),
                                  act_name);
                    dashboard.publish_event("RELAY_CTRL", "---", note);
                }
            }
            dashboard.set_relay_state(relay.is_on(), alert_relay.is_on());
        }

        // Xử lý lệnh hệ thống từ MQTT Dashboard (sync / reset_parked / reboot)
        SystemCommandAction sys_cmd = SystemCommandAction::NONE;
        if (dashboard.take_pending_system_command(&sys_cmd)) {
            if (sys_cmd == SystemCommandAction::RESET_PARKED) {
                parked.clear();
                dashboard.publish_event("PARKED_RESET", "---", "Reset danh sach xe & so slot ve 0");
                ESP_LOGI(TAG, "MQTT CMD -> RESET PARKED LIST");
            } else if (sys_cmd == SystemCommandAction::REBOOT) {
                ESP_LOGW(TAG, "MQTT CMD -> SYSTEM REBOOT");
                oled.print_line(2, "SYSTEM REBOOTING...");
                dashboard.publish_event("SYSTEM_REBOOT", "---", "Khoi dong lai ESP32 tu xa");
                relay.off();
                alert_relay.off();
                vTaskDelay(pdMS_TO_TICKS(350));
                esp_restart();
            } else if (sys_cmd == SystemCommandAction::SYNC) {
                ESP_LOGI(TAG, "MQTT CMD -> FORCE SYNC");
            }
        }

        // Xử lý lệnh điều khiển barie từ xa gửi từ MQTT Dashboard
        bool manual_open = false;
        if (dashboard.take_pending_command(&manual_open)) {
            if (manual_open && !barrier.is_open()) {
                ESP_LOGI(TAG, "MQTT CMD -> OPEN BARRIER");
                last_uid.fill(0);
                show_open_screen(oled, last_uid, "REMOTE OPEN...", mqtt_online);
                if (barrier.open() == ESP_OK) {
                    if (relay.on() != ESP_OK) {
                        ESP_LOGW(TAG, "Failed to turn relay on (remote)");
                    }
                    dashboard.set_relay_state(relay.is_on(), alert_relay.is_on());
                    open_start_ms = now_ms;
                    state = GateState::WAIT_CAR_PASS;
                    action = GateAction::MANUAL;
                    dashboard.set_barrier_state(true, "WAIT_CAR_PASS");
                } else {
                    ESP_LOGE(TAG, "Failed to open barrier (remote)");
                }
            } else if (!manual_open && barrier.is_open()) {
                ESP_LOGI(TAG, "MQTT CMD -> CLOSE BARRIER");
                // Nếu đang ở chế độ HOLD_OPEN mà bấm CLOSE -> đưa về AUTO
                if (dashboard.get_status().gate_mode == GateOperatingMode::HOLD_OPEN) {
                    dashboard.set_gate_mode(GateOperatingMode::AUTO);
                }
                close_and_reset(barrier,
                                relay,
                                alert_relay,
                                oled,
                                dashboard,
                                before_car,
                                after_car,
                                last_uid,
                                state,
                                action,
                                "MANUAL_CLOSE",
                                "Dong barie tu MQTT Dashboard");
                prev_before_car = before_car;
                prev_after_car = after_car;
            }
        }

        const ParkingStatus cur_status = dashboard.get_status();
        const uint8_t free_slots = (cur_status.total_slots >= cur_status.occupied_slots)
                                       ? (cur_status.total_slots - cur_status.occupied_slots)
                                       : 0;

        // Xử lý chuyển đổi chế độ vận hành cổng (AUTO / HOLD_OPEN / LOCKED)
        if (cur_status.gate_mode != prev_gate_mode) {
            const GateOperatingMode next_mode = cur_status.gate_mode;
            prev_gate_mode = next_mode;

            if (next_mode == GateOperatingMode::HOLD_OPEN) {
                ESP_LOGI(TAG, "Gate mode -> HOLD_OPEN");
                if (!barrier.is_open()) {
                    if (barrier.open() == ESP_OK) {
                        relay.on();
                    }
                } else {
                    relay.on();
                }
                last_uid.fill(0);
                state = GateState::IDLE;
                action = GateAction::NONE;
                dashboard.set_relay_state(relay.is_on(), alert_relay.is_on());
                dashboard.set_barrier_state(barrier.is_open(), "HOLD_OPEN");
                show_idle_screen(oled,
                                 before_car,
                                 after_car,
                                 free_slots,
                                 cur_status.total_slots,
                                 next_mode,
                                 mqtt_online);
            } else if (next_mode == GateOperatingMode::LOCKED) {
                ESP_LOGW(TAG, "Gate mode -> LOCKED");
                if (barrier.is_open()) {
                    close_and_reset(barrier,
                                    relay,
                                    alert_relay,
                                    oled,
                                    dashboard,
                                    before_car,
                                    after_car,
                                    last_uid,
                                    state,
                                    action,
                                    "LOCK_CLOSE",
                                    "Khoa cong bao tri - dong barie");
                } else {
                    relay.off();
                    dashboard.set_relay_state(relay.is_on(), alert_relay.is_on());
                    dashboard.set_barrier_state(false, "LOCKED");
                    show_idle_screen(oled,
                                     before_car,
                                     after_car,
                                     free_slots,
                                     cur_status.total_slots,
                                     next_mode,
                                     mqtt_online);
                }
            } else {
                // Trở về AUTO
                ESP_LOGI(TAG, "Gate mode -> AUTO");
                if (barrier.is_open() && state == GateState::IDLE) {
                    close_and_reset(barrier,
                                    relay,
                                    alert_relay,
                                    oled,
                                    dashboard,
                                    before_car,
                                    after_car,
                                    last_uid,
                                    state,
                                    action,
                                    "AUTO_CLOSE",
                                    "Chuyen ve AUTO - dong barie");
                } else {
                    dashboard.set_barrier_state(barrier.is_open(), "IDLE");
                    show_idle_screen(oled,
                                     before_car,
                                     after_car,
                                     free_slots,
                                     cur_status.total_slots,
                                     next_mode,
                                     mqtt_online);
                }
            }
        }

        // Nếu người dùng bấm Reset 0 từ Dashboard -> xóa danh sách thẻ đang đỗ để đồng bộ
        if (cur_status.occupied_slots == 0 && prev_occupied > 0 && state == GateState::IDLE) {
            parked.clear();
            dashboard.clear_parked_cards();
            ESP_LOGI(TAG, "Occupied reset to 0 -> cleared parked card list");
        }

        switch (state) {
            case GateState::FIRE_EMERGENCY: {
                break;
            }

            case GateState::IDLE: {
                const bool car_just_arrived_entry = before_car && !prev_before_car;
                if (before_car != prev_before_car || after_car != prev_after_car ||
                    cur_status.occupied_slots != prev_occupied ||
                    cur_status.total_slots != prev_total_slots ||
                    mqtt_online != prev_mqtt_online) {
                    prev_before_car = before_car;
                    prev_after_car = after_car;
                    prev_occupied = cur_status.occupied_slots;
                    prev_total_slots = cur_status.total_slots;
                    prev_mqtt_online = mqtt_online;
                    show_idle_screen(oled,
                                     before_car,
                                     after_car,
                                     free_slots,
                                     cur_status.total_slots,
                                     cur_status.gate_mode,
                                     mqtt_online);
                    ESP_LOGI(TAG,
                             "IR_BEFORE: %s | IR_AFTER: %s | Slots: %u/%u | Mode: %s | MQTT: %s",
                             before_car ? "CAR DETECTED" : "CLEAR",
                             after_car ? "CAR DETECTED" : "CLEAR",
                             static_cast<unsigned>(free_slots),
                             static_cast<unsigned>(cur_status.total_slots),
                             MqttDashboard::gate_mode_to_str(cur_status.gate_mode),
                             mqtt_online ? "ON" : "OFF");
                }

                // Xe vừa tới đầu vào khi bãi đã FULL -> báo sớm bằng 2 xung dài Relay IN2
                if (car_just_arrived_entry && free_slots == 0 &&
                    cur_status.gate_mode == GateOperatingMode::AUTO &&
                    now_ms >= full_alert_until_ms) {
                    ESP_LOGW(TAG, "Car arrived at entry while parking FULL -> alert relay");
                    dashboard.publish_event("PARKING_FULL", "---", "Xe den cong nhung bai da day");
                    signal_parking_full(alert_relay);
                    full_alert_until_ms = (esp_timer_get_time() / 1000) + FULL_ALERT_COOLDOWN_MS;
                }

                // Ở chế độ HOLD_OPEN barie đã mở thông làn -> không cần quẹt thẻ mở lại
                if (cur_status.gate_mode == GateOperatingMode::HOLD_OPEN) {
                    break;
                }

                // Đang giữ nút cứng để học thẻ vào Whitelist -> tạm dừng quẹt mở cổng
                if (hw_enrolling_hold || now_ms < lockout_until_ms) {
                    break;
                }

                if ((now_ms - last_rfid_poll_ms) >= RFID_POLL_INTERVAL_MS) {
                    last_rfid_poll_ms = now_ms;
                    const int64_t scan_start_us = esp_timer_get_time();
                    std::array<uint8_t, 4> uid{};
                    err = rfid.read_uid(uid);

                    if (err == ESP_OK) {
                        consecutive_rfid_err = 0;
                        dashboard.record_scan_result(true);
                        if (uid == cooldown_uid && now_ms < cooldown_until_ms) {
                            break;
                        }

                        dashboard.set_last_uid(uid);

                        if (cur_status.gate_mode == GateOperatingMode::LOCKED) {
                            ESP_LOGW(TAG, "Gate LOCKED -> reject card %02X:%02X:%02X:%02X",
                                     uid[0], uid[1], uid[2], uid[3]);
                            oled.print_line(4, "GATE LOCKED!");
                            dashboard.publish_event("GATE_LOCKED", uid, "Cong dang khoa bao tri");
                            signal_card_denied(alert_relay);
                            cooldown_uid = uid;
                            cooldown_until_ms = (esp_timer_get_time() / 1000) + SAME_CARD_COOLDOWN_MS;
                            show_idle_screen(oled,
                                             before_car,
                                             after_car,
                                             free_slots,
                                             cur_status.total_slots,
                                             cur_status.gate_mode,
                                             mqtt_online);
                            break;
                        }

                        const bool is_exit = parked.is_inside(uid);
                        const bool has_res = dashboard.has_reservation(uid);

                        if (!is_exit && !dashboard.is_card_authorized(uid)) {
                            ++consecutive_denied;
                            ESP_LOGW(TAG, "Card UID %02X:%02X:%02X:%02X DENIED (%u/%u)",
                                     uid[0], uid[1], uid[2], uid[3],
                                     static_cast<unsigned>(consecutive_denied),
                                     static_cast<unsigned>(MAX_CONSECUTIVE_DENIED));
                            oled.print_line(4, "CARD DENIED!");
                            dashboard.publish_event("CARD_DENIED", uid, "The chua co trong Whitelist");
                            signal_card_denied(alert_relay);
                            if (consecutive_denied >= MAX_CONSECUTIVE_DENIED) {
                                consecutive_denied = 0;
                                lockout_until_ms = (esp_timer_get_time() / 1000) + LOCKOUT_DURATION_MS;
                                oled.print_line(4, "LOCKED 10s!");
                                dashboard.publish_event("CLONE_LOCKOUT", uid,
                                                        "Quet the sai lien tiep - khoa tam 10s");
                            }
                            cooldown_uid = uid;
                            cooldown_until_ms = (esp_timer_get_time() / 1000) + SAME_CARD_COOLDOWN_MS;
                            show_idle_screen(oled,
                                             before_car,
                                             after_car,
                                             free_slots,
                                             cur_status.total_slots,
                                             cur_status.gate_mode,
                                             mqtt_online);
                        } else if (!is_exit && free_slots == 0 && !has_res) {
                            ESP_LOGW(TAG, "Parking FULL -> reject entry");
                            oled.print_line(4, "PARKING FULL!");
                            dashboard.publish_event("PARKING_FULL", uid, "Bai het cho trong");
                            signal_parking_full(alert_relay);
                            cooldown_uid = uid;
                            cooldown_until_ms = (esp_timer_get_time() / 1000) + SAME_CARD_COOLDOWN_MS;
                            full_alert_until_ms = (esp_timer_get_time() / 1000) + FULL_ALERT_COOLDOWN_MS;
                            show_idle_screen(oled,
                                             before_car,
                                             after_car,
                                             free_slots,
                                             cur_status.total_slots,
                                             cur_status.gate_mode,
                                             mqtt_online);
                        } else {
                            ESP_LOGI(TAG, "Card UID: %02X:%02X:%02X:%02X -> %s OPEN BARRIER",
                                     uid[0], uid[1], uid[2], uid[3], is_exit ? "EXIT" : "ENTRY");
                            last_uid = uid;
                            show_open_screen(oled,
                                             uid,
                                             is_exit ? "EXIT - GOODBYE!" : "PLEASE ENTER...",
                                             mqtt_online);

                            if (barrier.open() == ESP_OK) {
                                if (relay.on() != ESP_OK) {
                                    ESP_LOGW(TAG, "Failed to turn relay on");
                                }
                                dashboard.set_relay_state(relay.is_on(), alert_relay.is_on());
                                open_start_ms = now_ms;
                                state = GateState::WAIT_CAR_PASS;
                                action = is_exit ? GateAction::EXIT : GateAction::ENTRY;
                                dashboard.set_barrier_state(true, "WAIT_CAR_PASS");
                                consecutive_denied = 0;
                                dashboard.publish_event(
                                    is_exit ? "CARD_EXIT_OPEN" : "CARD_ENTRY_OPEN",
                                    uid,
                                    is_exit ? "Quet the ra - mo barie" : "Quet the vao - mo barie");
                                const uint32_t latency_ms = static_cast<uint32_t>(
                                    (esp_timer_get_time() - scan_start_us) / 1000LL);
                                dashboard.set_last_latency_ms(latency_ms);
                            } else {
                                ESP_LOGE(TAG, "Failed to open barrier");
                                show_idle_screen(oled,
                                                 before_car,
                                                 after_car,
                                                 free_slots,
                                                 cur_status.total_slots,
                                                 cur_status.gate_mode,
                                                 mqtt_online);
                            }
                        }
                    } else if (err != ESP_ERR_NOT_FOUND) {
                        dashboard.record_scan_result(false);
                        ++consecutive_rfid_err;
                        ESP_LOGW(TAG, "RC522 read error (%u): %s",
                                 static_cast<unsigned>(consecutive_rfid_err),
                                 esp_err_to_name(err));
                        if (consecutive_rfid_err >= 5) {
                            consecutive_rfid_err = 0;
                            rfid.antenna_off();
                            vTaskDelay(pdMS_TO_TICKS(10));
                            rfid.antenna_on();
                        }
                    }
                }
                break;
            }

            case GateState::WAIT_CAR_PASS: {
                // Đi vào (ENTRY): bắt buộc IR 2 (after_car) nhận mới chuyển CAR PASSING.
                // Đi ra  (EXIT):  bắt buộc IR 1 (before_car) nhận mới chuyển CAR EXITING.
                // Nếu quá no_pass_timeout_ms mà cảm biến đích chưa nhận (kể cả khi cảm biến đầu đang detected) -> TIMEOUT.
                const bool car_entered_gate = (action == GateAction::EXIT) ? before_car : after_car;
                const bool timed_out =
                    (now_ms - open_start_ms) >= static_cast<int64_t>(cur_status.no_pass_timeout_ms);
                const bool should_timeout =
                    ((action == GateAction::ENTRY || action == GateAction::EXIT) && timed_out) ||
                    (action == GateAction::MANUAL && !any_car && timed_out);

                if (car_entered_gate) {
                    ESP_LOGI(TAG, "Car passing gate (%s)",
                             action == GateAction::EXIT ? "EXIT" : "ENTRY");
                    show_open_screen(oled,
                                     last_uid,
                                     action == GateAction::EXIT ? "CAR EXITING..." : "CAR PASSING...",
                                     mqtt_online);
                    state = GateState::CAR_PASSING;
                    dashboard.set_barrier_state(true, "CAR_PASSING");
                } else if (should_timeout) {
                    const char* act_str = (action == GateAction::EXIT)
                                              ? "EXIT"
                                              : ((action == GateAction::ENTRY) ? "ENTRY" : "MANUAL");
                    ESP_LOGI(TAG, "No car passed (timeout, %s) -> CLOSE BARRIER", act_str);
                    close_and_reset(barrier,
                                    relay,
                                    alert_relay,
                                    oled,
                                    dashboard,
                                    before_car,
                                    after_car,
                                    last_uid,
                                    state,
                                    action,
                                    "TIMEOUT_CLOSE",
                                    "Khong co xe qua - tu dong");
                    prev_before_car = before_car;
                    prev_after_car = after_car;
                }
                break;
            }

            case GateState::CAR_PASSING: {
                if (!any_car) {
                    ESP_LOGI(TAG, "Car cleared both IRs -> wait %u ms to close",
                             static_cast<unsigned>(cur_status.close_delay_ms));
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
                } else if ((now_ms - clear_start_ms) >= static_cast<int64_t>(cur_status.close_delay_ms)) {
                    ESP_LOGI(TAG, "Safe to close -> CLOSE BARRIER");
                    const char* close_evt = "BARRIER_CLOSED";
                    const char* close_note = "Dong barie";

                    if (action == GateAction::ENTRY) {
                        if (parked.mark_entered(last_uid)) {
                            dashboard.mark_card_entered(last_uid);
                        }
                        cooldown_uid = last_uid;
                        cooldown_until_ms = now_ms + SAME_CARD_COOLDOWN_MS;
                        close_evt = "CAR_ENTERED";
                        close_note = "Xe da vao bai - giam 1 cho trong";
                    } else if (action == GateAction::EXIT) {
                        if (parked.mark_exited(last_uid)) {
                            dashboard.mark_card_exited(last_uid);
                        }
                        cooldown_uid = last_uid;
                        cooldown_until_ms = now_ms + SAME_CARD_COOLDOWN_MS;
                        close_evt = "CAR_EXITED";
                        close_note = "Xe da ra khoi bai - tra lai 1 cho trong";
                    }

                    close_and_reset(barrier,
                                    relay,
                                    alert_relay,
                                    oled,
                                    dashboard,
                                    before_car,
                                    after_car,
                                    last_uid,
                                    state,
                                    action,
                                    close_evt,
                                    close_note);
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
