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

enum class GateOperatingMode : uint8_t {
    AUTO = 0,       // Tự động theo RFID + IR
    HOLD_OPEN = 1,  // Mở thông làn liên tục (sự kiện / khẩn cấp)
    LOCKED = 2,     // Khóa bãi / bảo trì (từ chối thẻ quẹt mới)
};

enum class RelayCommandAction : uint8_t {
    OFF = 0,
    ON = 1,
    TOGGLE = 2,
    PULSE = 3,
    TEST_ALARM = 4,
};

struct RelayCommand {
    uint8_t channel = 1;  // 1 = IN1 (GPIO26), 2 = IN2 (GPIO27)
    RelayCommandAction action = RelayCommandAction::OFF;
    uint32_t pulse_ms = 500;
};

enum class SystemCommandAction : uint8_t {
    NONE = 0,
    SYNC = 1,
    RESET_PARKED = 2,
    CLEAR_CARDS = 3,
    REBOOT = 4,
};

struct MqttDashboardConfig {
    bool manage_wifi = true;                        // false nếu đã tự khởi tạo Wi-Fi bên ngoài
    const char* wifi_ssid = "";                     // Tên Wi-Fi (STA)
    const char* wifi_password = "";                 // Mật khẩu Wi-Fi

    // IP máy tính chạy Mosquitto trong mạng LAN (xem bằng lệnh `hostname -I` hoặc `ip a`)
    const char* broker_uri = "mqtt://192.168.1.100:1883";
    const char* broker_cert_pem = nullptr;          // CA cert PEM tùy chọn khi dùng mqtts:// (TLS)
    const char* backup_broker_uri = "";             // Broker dự phòng khi server chính sập (tùy chọn)
    uint16_t dashboard_web_port = 8000;             // Cổng web LAN (python3 -m http.server 8000)
    const char* username = "";                      // Tùy chọn (nếu dùng broker có xác thực)
    const char* password = "";                      // Tùy chọn
    const char* client_id = "";                     // Để "" sẽ tự sinh theo MAC ESP32
    const char* topic_prefix = "smart_parking/gate1";
    const char* hmac_secret = "SMART_PARKING_2026"; // Khóa ký xác thực event payload (SHA-256)

    uint8_t total_slots = 4;
    bool require_whitelist = false;
    GateOperatingMode gate_mode = GateOperatingMode::AUTO;
    uint32_t close_delay_ms = 1000;
    uint32_t no_pass_timeout_ms = 8000;
    bool enable_nvs_persistence = true;             // Lưu bền slots/whitelist/settings chống mất điện & sập server

    // Xác thực Admin (SHA-256) cho mọi lệnh điều khiển gửi từ Server -> ESP32
    // Mặc định: tài khoản "admin" / mật khẩu "admin" lưu dưới dạng SHA-256 (không lưu plaintext)
    bool require_cmd_auth = true;
    const char* admin_user_sha256 = "8c6976e5b5410415bde908bd4dee15dfb167a9c873fc4bb8a81f6f2ab448a918";
    const char* admin_pass_sha256 = "8c6976e5b5410415bde908bd4dee15dfb167a9c873fc4bb8a81f6f2ab448a918";
};

struct ParkingStatus {
    bool barrier_open = false;
    bool ir_before = false;
    bool ir_after = false;
    bool relay1_on = false;
    bool relay2_on = false;
    uint8_t total_slots = 4;
    uint8_t occupied_slots = 0;
    uint8_t reserved_slots = 0;
    bool require_whitelist = false;
    bool auth_required = true;
    GateOperatingMode gate_mode = GateOperatingMode::AUTO;
    uint32_t close_delay_ms = 1000;
    uint32_t no_pass_timeout_ms = 8000;
    uint8_t active_broker_index = 0;  // 0 = primary, 1 = backup
    uint8_t offline_queue_count = 0;
    uint32_t last_latency_ms = 0;
    uint32_t scan_ok = 0;
    uint32_t scan_err = 0;
    float temperature_c = 0.0f;
    float humidity_pct = 0.0f;
    bool dht_valid = false;
    bool fire_alert = false;
    bool tls_enabled = false;
    bool hmac_enabled = false;
    std::array<char, 24> gate_state{};
    std::array<char, 20> last_uid{};
};

struct AuthorizedCard {
    std::array<uint8_t, 4> uid{};
    std::array<char, 32> label{};
    std::array<char, 17> pin_hash{};  // 16 hex đầu SHA256("UID:PIN") cho Driver WebApp
    bool active = false;
};

struct ParkedVehicle {
    std::array<uint8_t, 4> uid{};
    int64_t entry_uptime_s = 0;
    bool active = false;
};

struct SlotReservation {
    std::array<uint8_t, 4> uid{};
    int64_t expire_uptime_s = 0;
    bool active = false;
};

struct BufferedEvent {
    int64_t uptime_s = 0;
    std::array<char, 32> event{};
    std::array<char, 20> uid{};
    std::array<char, 72> note{};
    bool valid = false;
};

class MqttDashboard {
public:
    static constexpr size_t MAX_CARDS = 32;
    static constexpr size_t MAX_PARKED = 32;
    static constexpr size_t MAX_RESERVATIONS = 16;
    static constexpr size_t MAX_OFFLINE_EVENTS = 24;
    static constexpr int64_t DEFAULT_RESERVE_TTL_S = 900;
    static constexpr uint32_t MIN_CLOSE_DELAY_MS = 200;
    static constexpr uint32_t MAX_CLOSE_DELAY_MS = 15000;
    static constexpr uint32_t MIN_NO_PASS_TIMEOUT_MS = 2000;
    static constexpr uint32_t MAX_NO_PASS_TIMEOUT_MS = 60000;

    using BarrierCommandCallback = esp_err_t (*)(bool open, void* user_ctx);

    explicit MqttDashboard(const MqttDashboardConfig& cfg = {});
    ~MqttDashboard();

    MqttDashboard(const MqttDashboard&) = delete;
    MqttDashboard& operator=(const MqttDashboard&) = delete;

    esp_err_t init();
    esp_err_t deinit();

    // Gọi định kỳ trong vòng lặp chính: duy trì heartbeat, tự động thử lại Wi-Fi/failover khi server sập
    void poll_maintenance();

    bool is_initialized() const { return initialized_; }
    bool is_wifi_connected() const;
    bool is_mqtt_connected() const;
    uint8_t active_broker_index() const;
    size_t offline_event_count() const;
    void get_esp_ip_str(char* out_buf, size_t buf_size) const;
    void get_dashboard_url(char* out_buf, size_t buf_size) const;
    void log_lan_access_info() const;

    // Cập nhật trạng thái từ vòng lặp chính (tự publish MQTT khi có thay đổi)
    void set_barrier_state(bool open, const char* gate_state);
    void set_ir_state(bool before_car, bool after_car);
    void set_relay_state(bool relay1_on, bool relay2_on);
    void set_last_uid(const std::array<uint8_t, 4>& uid);
    void set_slots(uint8_t occupied, uint8_t total);
    void increment_occupied();
    void decrement_occupied();
    void set_gate_mode(GateOperatingMode mode);
    void set_timings(uint32_t close_delay_ms, uint32_t no_pass_timeout_ms);
    void set_last_latency_ms(uint32_t latency_ms);
    void record_scan_result(bool ok);
    void set_environment(float temp_c, float hum_pct, bool fire_alert, bool valid);
    ParkingStatus get_status() const;

    // Theo dõi xe đang đỗ & đặt chỗ trên RAM (nhanh, không ghi mòn Flash)
    bool is_card_parked(const std::array<uint8_t, 4>& uid) const;
    bool mark_card_entered(const std::array<uint8_t, 4>& uid);
    bool mark_card_exited(const std::array<uint8_t, 4>& uid);
    void clear_parked_cards();
    size_t parked_count() const;

    esp_err_t reserve_slot(const std::array<uint8_t, 4>& uid,
                           int64_t duration_s = DEFAULT_RESERVE_TTL_S);
    esp_err_t cancel_reservation(const std::array<uint8_t, 4>& uid);
    bool has_reservation(const std::array<uint8_t, 4>& uid) const;
    void expire_stale_reservations();

    // Publish chủ động lên MQTT Broker (tự buffer sự kiện vào NVS/RAM nếu server đang sập)
    esp_err_t publish_status();
    esp_err_t publish_event(const char* event, const char* uid, const char* note = "");
    esp_err_t publish_event(const char* event,
                            const std::array<uint8_t, 4>& uid,
                            const char* note = "");
    esp_err_t publish_cards();
    esp_err_t publish_parked();

    // Quản lý danh sách thẻ RFID hợp lệ (whitelist + PIN hash)
    esp_err_t add_card(const std::array<uint8_t, 4>& uid,
                       const char* label = "",
                       const char* pin = "1234");
    esp_err_t remove_card(const std::array<uint8_t, 4>& uid);
    void clear_cards();
    bool is_card_authorized(const std::array<uint8_t, 4>& uid) const;
    bool is_whitelist_required() const;
    void set_whitelist_required(bool required);
    size_t card_count() const;

    // Nhận lệnh điều khiển từ Dashboard MQTT (an toàn luồng với Servo/OLED/Relay)
    void set_barrier_callback(BarrierCommandCallback cb, void* user_ctx = nullptr);
    bool take_pending_command(bool* out_open);
    bool take_pending_relay_command(RelayCommand* out_cmd);
    bool take_pending_system_command(SystemCommandAction* out_action);

    // Xác thực & quản lý tài khoản Admin (SHA-256) cho lệnh Server -> ESP32
    bool verify_admin_hashes(const char* user_sha256, const char* pass_sha256) const;
    bool verify_admin_credentials(const char* username, const char* password) const;
    esp_err_t update_admin_hashes(const char* new_user_sha256, const char* new_pass_sha256);

    // Tiện ích (public để tái sử dụng & unit test)
    static void sha256_hex(const char* input, char out_hex[65]);
    static void compute_pin_hash(const std::array<uint8_t, 4>& uid,
                                 const char* pin,
                                 char out_hex[17]);
    static void compute_event_tag(const char* secret,
                                  int64_t uptime_s,
                                  const char* event,
                                  const char* uid,
                                  char out_hex[17]);
    static bool is_valid_sha256_hex(const char* hex);
    static bool constant_time_equals(const char* a, const char* b);
    static const char* gate_mode_to_str(GateOperatingMode mode);
    static bool parse_gate_mode(const char* str, GateOperatingMode* out_mode);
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

    void init_nvs_and_load();
    void save_config_to_nvs();
    void save_cards_to_nvs();
    void save_auth_to_nvs();
    void save_offline_to_nvs();
    uint8_t count_parked_unlocked() const;
    uint8_t count_reservations_unlocked() const;
    bool verify_driver_pin_hash(const std::array<uint8_t, 4>& uid, const char* pin_hash) const;

    bool verify_command_auth(const char* json) const;
    void publish_auth_result(const char* req_id, const char* action, bool ok, const char* error = "");
    esp_err_t publish_env();
    esp_err_t publish_guard_status();
    esp_err_t publish_guard_parked();
    esp_err_t publish_user_vehicle(const std::array<uint8_t, 4>& uid, bool parked, int64_t entry_uptime_s);

    void queue_offline_event(const char* event, const char* uid, const char* note, int64_t uptime_s);
    void flush_offline_events();
    const char* current_broker_uri_unlocked() const;
    bool has_backup_broker() const;
    void maybe_failover_broker();

    bool lock() const;
    void unlock() const;

    void handle_mqtt_connected();
    void handle_mqtt_disconnected();
    void handle_mqtt_message(const char* topic,
                             size_t topic_len,
                             const char* data,
                             size_t data_len);

    void handle_barrier_command(bool open);
    void handle_slots_command(const char* json);
    void handle_cards_command(const char* json);
    void handle_settings_command(const char* json);
    void handle_relay_command(const char* json);
    void handle_system_command(const char* json);
    void handle_auth_command(const char* json);
    void handle_reserve_command(const char* json);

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
    bool nvs_ready_ = false;

    bool wifi_started_ = false;
    bool wifi_connected_ = false;
    int64_t last_wifi_retry_ms_ = 0;
    std::array<char, 20> esp_ip_{};
    esp_netif_t* sta_netif_ = nullptr;
    esp_event_handler_instance_t wifi_evt_instance_ = nullptr;
    esp_event_handler_instance_t ip_evt_instance_ = nullptr;

    esp_mqtt_client_handle_t mqtt_client_ = nullptr;
    bool mqtt_connected_ = false;
    uint8_t active_broker_index_ = 0;
    uint8_t consecutive_disconnects_ = 0;
    int64_t last_heartbeat_ms_ = 0;
    int64_t last_mqtt_failover_ms_ = 0;

    std::array<char, 64> topic_prefix_{};
    std::array<char, 80> topic_online_{};
    std::array<char, 80> topic_status_{};
    std::array<char, 80> topic_event_{};
    std::array<char, 80> topic_cards_{};
    std::array<char, 80> topic_parked_{};
    std::array<char, 80> topic_env_{};
    std::array<char, 80> topic_guard_status_{};
    std::array<char, 80> topic_guard_parked_{};
    std::array<char, 80> topic_auth_res_{};
    std::array<char, 80> topic_cmd_barrier_{};
    std::array<char, 80> topic_cmd_slots_{};
    std::array<char, 80> topic_cmd_cards_{};
    std::array<char, 80> topic_cmd_settings_{};
    std::array<char, 80> topic_cmd_relay_{};
    std::array<char, 80> topic_cmd_system_{};
    std::array<char, 80> topic_cmd_auth_{};
    std::array<char, 80> topic_cmd_reserve_{};
    std::array<char, 32> client_id_{};

    std::array<char, 65> admin_user_hash_{};
    std::array<char, 65> admin_pass_hash_{};

    ParkingStatus status_{};
    std::array<AuthorizedCard, MAX_CARDS> cards_{};
    std::array<ParkedVehicle, MAX_PARKED> parked_{};
    std::array<SlotReservation, MAX_RESERVATIONS> reservations_{};

    std::array<BufferedEvent, MAX_OFFLINE_EVENTS> offline_events_{};
    size_t offline_head_ = 0;
    size_t offline_count_ = 0;

    BarrierCommandCallback barrier_cb_ = nullptr;
    void* barrier_cb_ctx_ = nullptr;
    bool has_pending_cmd_ = false;
    bool pending_cmd_open_ = false;

    bool has_pending_relay_cmd_ = false;
    RelayCommand pending_relay_cmd_{};

    bool has_pending_sys_cmd_ = false;
    SystemCommandAction pending_sys_cmd_ = SystemCommandAction::NONE;
};
