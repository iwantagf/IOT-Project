#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mqtt_client.h"

struct MqttDashboardConfig {
    bool manage_wifi = true;                        // false nếu đã tự khởi tạo Wi-Fi bên ngoài
    const char* wifi_ssid = "";                     // Tên Wi-Fi (STA)
    const char* wifi_password = "";                 // Mật khẩu Wi-Fi

    // IP máy tính chạy Mosquitto trong mạng LAN (xem bằng lệnh `hostname -I` hoặc `ip a`)
    const char* broker_uri = "mqtt://192.168.1.100:1883";
    uint16_t dashboard_web_port = 8000;             // Cổng web LAN (python3 -m http.server 8000)
    const char* username = "";                      // Tùy chọn (nếu dùng broker có xác thực)
    const char* password = "";                      // Tùy chọn
    const char* client_id = "";                     // Để "" sẽ tự sinh theo MAC ESP32
    const char* topic_prefix = "smart_parking/gate1";

    uint8_t total_slots = 4;
    bool require_whitelist = false;
};

struct ParkingStatus {
    bool barrier_open = false;
    bool ir_before = false;
    bool ir_after = false;
    uint8_t total_slots = 4;
    uint8_t occupied_slots = 0;
    bool require_whitelist = false;
    std::array<char, 24> gate_state{};
    std::array<char, 20> last_uid{};
};

struct AuthorizedCard {
    std::array<uint8_t, 4> uid{};
    std::array<char, 32> label{};
    bool active = false;
};

class MqttDashboard {
public:
    static constexpr size_t MAX_CARDS = 32;

    using BarrierCommandCallback = esp_err_t (*)(bool open, void* user_ctx);

    explicit MqttDashboard(const MqttDashboardConfig& cfg = {});
    ~MqttDashboard();

    MqttDashboard(const MqttDashboard&) = delete;
    MqttDashboard& operator=(const MqttDashboard&) = delete;

    esp_err_t init();
    esp_err_t deinit();

    bool is_initialized() const { return initialized_; }
    bool is_wifi_connected() const;
    bool is_mqtt_connected() const;
    void get_esp_ip_str(char* out_buf, size_t buf_size) const;
    void get_dashboard_url(char* out_buf, size_t buf_size) const;
    void log_lan_access_info() const;

    // Cập nhật trạng thái từ vòng lặp chính (tự publish MQTT khi có thay đổi)
    void set_barrier_state(bool open, const char* gate_state);
    void set_ir_state(bool before_car, bool after_car);
    void set_last_uid(const std::array<uint8_t, 4>& uid);
    void set_slots(uint8_t occupied, uint8_t total);
    void increment_occupied();
    void decrement_occupied();
    ParkingStatus get_status() const;

    // Publish chủ động lên MQTT Broker
    esp_err_t publish_status();
    esp_err_t publish_event(const char* event, const char* uid, const char* note = "");
    esp_err_t publish_event(const char* event,
                            const std::array<uint8_t, 4>& uid,
                            const char* note = "");
    esp_err_t publish_cards();

    // Quản lý danh sách thẻ RFID hợp lệ (whitelist)
    esp_err_t add_card(const std::array<uint8_t, 4>& uid, const char* label = "");
    esp_err_t remove_card(const std::array<uint8_t, 4>& uid);
    bool is_card_authorized(const std::array<uint8_t, 4>& uid) const;
    bool is_whitelist_required() const;
    void set_whitelist_required(bool required);
    size_t card_count() const;

    // Nhận lệnh điều khiển barie từ Dashboard MQTT:
    // - Cách 1: Đăng ký callback trực tiếp
    // - Cách 2: Poll take_pending_command() trong vòng lặp chính (an toàn luồng với Servo/OLED)
    void set_barrier_callback(BarrierCommandCallback cb, void* user_ctx = nullptr);
    bool take_pending_command(bool* out_open);

    // Tiện ích (public để tái sử dụng & unit test)
    static void format_uid(const std::array<uint8_t, 4>& uid, char* out_buf, size_t buf_size);
    static bool parse_uid(const char* str, std::array<uint8_t, 4>& out_uid);
    static void escape_json_string(const char* src, char* dst, size_t dst_size);
    static void build_topic(const char* prefix,
                            const char* suffix,
                            char* out_buf,
                            size_t buf_size);

private:
    esp_err_t init_wifi();
    void deinit_wifi();
    esp_err_t start_mqtt();
    void stop_mqtt();

    bool lock() const;
    void unlock() const;

    void handle_mqtt_connected();
    void handle_mqtt_message(const char* topic,
                             size_t topic_len,
                             const char* data,
                             size_t data_len);

    void handle_barrier_command(bool open);
    void handle_slots_command(const char* json);
    void handle_cards_command(const char* json);
    void handle_settings_command(const char* json);

    static void wifi_event_handler(void* arg,
                                   esp_event_base_t event_base,
                                   int32_t event_id,
                                   void* event_data);
    static void mqtt_event_handler(void* handler_args,
                                   esp_event_base_t base,
                                   int32_t event_id,
                                   void* event_data);

    static bool extract_json_string(const char* json,
                                    const char* key,
                                    char* out_val,
                                    size_t out_size);
    static bool extract_json_int(const char* json, const char* key, int* out_val);
    static bool extract_json_bool(const char* json, const char* key, bool* out_val);

    MqttDashboardConfig cfg_;
    mutable SemaphoreHandle_t mutex_ = nullptr;
    bool initialized_ = false;

    bool wifi_started_ = false;
    bool wifi_connected_ = false;
    std::array<char, 20> esp_ip_{};
    esp_netif_t* sta_netif_ = nullptr;
    esp_event_handler_instance_t wifi_evt_instance_ = nullptr;
    esp_event_handler_instance_t ip_evt_instance_ = nullptr;

    esp_mqtt_client_handle_t mqtt_client_ = nullptr;
    bool mqtt_connected_ = false;

    std::array<char, 64> topic_prefix_{};
    std::array<char, 80> topic_online_{};
    std::array<char, 80> topic_status_{};
    std::array<char, 80> topic_event_{};
    std::array<char, 80> topic_cards_{};
    std::array<char, 80> topic_cmd_barrier_{};
    std::array<char, 80> topic_cmd_slots_{};
    std::array<char, 80> topic_cmd_cards_{};
    std::array<char, 80> topic_cmd_settings_{};
    std::array<char, 32> client_id_{};

    ParkingStatus status_{};
    std::array<AuthorizedCard, MAX_CARDS> cards_{};

    BarrierCommandCallback barrier_cb_ = nullptr;
    void* barrier_cb_ctx_ = nullptr;
    bool has_pending_cmd_ = false;
    bool pending_cmd_open_ = false;
};
