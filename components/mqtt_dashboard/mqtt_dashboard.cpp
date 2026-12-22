#include "mqtt_dashboard.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

namespace {

constexpr const char* TAG = "MQTT_DASH";

void copy_str(char* dst, size_t dst_size, const char* src) {
    if (dst == nullptr || dst_size == 0) {
        return;
    }
    if (src == nullptr) {
        dst[0] = '\0';
        return;
    }
    std::snprintf(dst, dst_size, "%s", src);
}

int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool iequals(const char* a, const char* b) {
    if (a == nullptr || b == nullptr) return false;
    while (*a != '\0' && *b != '\0') {
        if (std::tolower(static_cast<unsigned char>(*a)) !=
            std::tolower(static_cast<unsigned char>(*b))) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

}  // namespace

MqttDashboard::MqttDashboard(const MqttDashboardConfig& cfg) : cfg_(cfg) {
    status_.total_slots = (cfg_.total_slots == 0) ? 1 : cfg_.total_slots;
    status_.occupied_slots = 0;
    status_.require_whitelist = cfg_.require_whitelist;
    copy_str(status_.gate_state.data(), status_.gate_state.size(), "IDLE");
    copy_str(status_.last_uid.data(), status_.last_uid.size(), "---");

    const char* prefix = (cfg_.topic_prefix != nullptr && cfg_.topic_prefix[0] != '\0')
                             ? cfg_.topic_prefix
                             : "smart_parking/gate1";
    copy_str(topic_prefix_.data(), topic_prefix_.size(), prefix);

    build_topic(topic_prefix_.data(), "online", topic_online_.data(), topic_online_.size());
    build_topic(topic_prefix_.data(), "status", topic_status_.data(), topic_status_.size());
    build_topic(topic_prefix_.data(), "event", topic_event_.data(), topic_event_.size());
    build_topic(topic_prefix_.data(), "cards", topic_cards_.data(), topic_cards_.size());
    build_topic(topic_prefix_.data(), "cmd/barrier", topic_cmd_barrier_.data(), topic_cmd_barrier_.size());
    build_topic(topic_prefix_.data(), "cmd/slots", topic_cmd_slots_.data(), topic_cmd_slots_.size());
    build_topic(topic_prefix_.data(), "cmd/cards", topic_cmd_cards_.data(), topic_cmd_cards_.size());
    build_topic(topic_prefix_.data(), "cmd/settings", topic_cmd_settings_.data(), topic_cmd_settings_.size());
}

MqttDashboard::~MqttDashboard() {
    deinit();
}

bool MqttDashboard::lock() const {
    if (mutex_ == nullptr) {
        return true;
    }
    return xSemaphoreTake(mutex_, pdMS_TO_TICKS(500)) == pdTRUE;
}

void MqttDashboard::unlock() const {
    if (mutex_ != nullptr) {
        xSemaphoreGive(mutex_);
    }
}

void MqttDashboard::format_uid(const std::array<uint8_t, 4>& uid, char* out_buf, size_t buf_size) {
    if (out_buf == nullptr || buf_size == 0) {
        return;
    }
    std::snprintf(out_buf, buf_size, "%02X:%02X:%02X:%02X",
                  uid[0], uid[1], uid[2], uid[3]);
}

bool MqttDashboard::parse_uid(const char* str, std::array<uint8_t, 4>& out_uid) {
    if (str == nullptr) {
        return false;
    }

    std::array<uint8_t, 4> parsed{};
    size_t byte_idx = 0;
    const char* p = str;

    while (*p != '\0' && byte_idx < 4) {
        while (*p == ' ' || *p == ':' || *p == '-' || *p == '\t') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        const int hi = hex_nibble(*p++);
        const int lo = (*p != '\0') ? hex_nibble(*p++) : -1;
        if (hi < 0 || lo < 0) {
            return false;
        }
        parsed[byte_idx++] = static_cast<uint8_t>((hi << 4) | lo);
    }

    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (byte_idx != 4 || *p != '\0') {
        return false;
    }

    out_uid = parsed;
    return true;
}

void MqttDashboard::escape_json_string(const char* src, char* dst, size_t dst_size) {
    if (dst == nullptr || dst_size == 0) {
        return;
    }
    if (src == nullptr) {
        dst[0] = '\0';
        return;
    }

    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j + 1 < dst_size; ++i) {
        const unsigned char c = static_cast<unsigned char>(src[i]);
        if (c == '"' || c == '\\') {
            if (j + 2 >= dst_size) break;
            dst[j++] = '\\';
            dst[j++] = static_cast<char>(c);
        } else if (c == '\n') {
            if (j + 2 >= dst_size) break;
            dst[j++] = '\\';
            dst[j++] = 'n';
        } else if (c == '\r') {
            if (j + 2 >= dst_size) break;
            dst[j++] = '\\';
            dst[j++] = 'r';
        } else if (c == '\t') {
            if (j + 2 >= dst_size) break;
            dst[j++] = '\\';
            dst[j++] = 't';
        } else if (c >= 0x20) {
            dst[j++] = static_cast<char>(c);
        }
    }
    dst[j] = '\0';
}

void MqttDashboard::build_topic(const char* prefix,
                                const char* suffix,
                                char* out_buf,
                                size_t buf_size) {
    if (out_buf == nullptr || buf_size == 0) {
        return;
    }
    const char* p = (prefix != nullptr && prefix[0] != '\0') ? prefix : "smart_parking/gate1";
    const char* s = (suffix != nullptr) ? suffix : "";

    size_t plen = std::strlen(p);
    while (plen > 0 && p[plen - 1] == '/') {
        --plen;
    }
    while (*s == '/') {
        ++s;
    }
    std::snprintf(out_buf, buf_size, "%.*s/%s", static_cast<int>(plen), p, s);
}

esp_err_t MqttDashboard::init() {
    if (initialized_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (cfg_.broker_uri == nullptr || cfg_.broker_uri[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    if (mutex_ == nullptr) {
        mutex_ = xSemaphoreCreateMutex();
        if (mutex_ == nullptr) {
            return ESP_ERR_NO_MEM;
        }
    }

    if (cfg_.manage_wifi) {
        esp_err_t err = init_wifi();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Wi-Fi init failed: %s", esp_err_to_name(err));
            return err;
        }
    } else {
        esp_err_t err = start_mqtt();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "MQTT start failed: %s", esp_err_to_name(err));
            return err;
        }
    }

    initialized_ = true;
    ESP_LOGI(TAG, "MQTT Dashboard initialized (broker=%s, prefix=%s)",
             cfg_.broker_uri, topic_prefix_.data());
    return ESP_OK;
}

esp_err_t MqttDashboard::deinit() {
    stop_mqtt();
    deinit_wifi();

    if (mutex_ != nullptr) {
        vSemaphoreDelete(mutex_);
        mutex_ = nullptr;
    }
    initialized_ = false;
    return ESP_OK;
}

bool MqttDashboard::is_wifi_connected() const {
    if (!lock()) return false;
    const bool connected = wifi_connected_;
    unlock();
    return connected;
}

bool MqttDashboard::is_mqtt_connected() const {
    if (!lock()) return false;
    const bool connected = mqtt_connected_;
    unlock();
    return connected;
}

void MqttDashboard::get_esp_ip_str(char* out_buf, size_t buf_size) const {
    if (out_buf == nullptr || buf_size == 0) return;
    if (!lock()) {
        copy_str(out_buf, buf_size, "0.0.0.0");
        return;
    }
    copy_str(out_buf, buf_size, (esp_ip_[0] != '\0') ? esp_ip_.data() : "0.0.0.0");
    unlock();
}

void MqttDashboard::get_dashboard_url(char* out_buf, size_t buf_size) const {
    if (out_buf == nullptr || buf_size == 0) return;

    const char* uri = (cfg_.broker_uri != nullptr) ? cfg_.broker_uri : "";
    const char* host_start = std::strstr(uri, "://");
    host_start = (host_start != nullptr) ? (host_start + 3) : uri;

    const char* host_end = host_start;
    while (*host_end != '\0' && *host_end != ':' && *host_end != '/') {
        ++host_end;
    }

    const size_t host_len = static_cast<size_t>(host_end - host_start);
    if (host_len == 0) {
        std::snprintf(out_buf, buf_size, "http://127.0.0.1:%u",
                      static_cast<unsigned>(cfg_.dashboard_web_port));
        return;
    }

    std::snprintf(out_buf,
                  buf_size,
                  "http://%.*s:%u",
                  static_cast<int>(host_len),
                  host_start,
                  static_cast<unsigned>(cfg_.dashboard_web_port));
}

void MqttDashboard::log_lan_access_info() const {
    char esp_ip[20]{};
    char dash_url[80]{};
    get_esp_ip_str(esp_ip, sizeof(esp_ip));
    get_dashboard_url(dash_url, sizeof(dash_url));

    ESP_LOGI(TAG, "==============================================");
    ESP_LOGI(TAG, "ESP32 LAN IP  : %s", esp_ip);
    ESP_LOGI(TAG, "MQTT Broker   : %s", cfg_.broker_uri);
    ESP_LOGI(TAG, "Dashboard LAN : %s", dash_url);
    ESP_LOGI(TAG, "Topic Prefix  : %s", topic_prefix_.data());
    ESP_LOGI(TAG, "==============================================");
}

void MqttDashboard::wifi_event_handler(void* arg,
                                       esp_event_base_t event_base,
                                       int32_t event_id,
                                       void* event_data) {
    auto* self = static_cast<MqttDashboard*>(arg);
    if (self == nullptr) {
        return;
    }

    if (event_base == WIFI_EVENT) {
        if (event_id == WIFI_EVENT_STA_START) {
            esp_wifi_connect();
        } else if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
            if (self->lock()) {
                self->wifi_connected_ = false;
                self->unlock();
            }
            ESP_LOGW(TAG, "Wi-Fi disconnected, reconnecting...");
            esp_wifi_connect();
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        const auto* evt = static_cast<const ip_event_got_ip_t*>(event_data);
        char ip_buf[20]{};
        std::snprintf(ip_buf, sizeof(ip_buf), IPSTR, IP2STR(&evt->ip_info.ip));
        if (self->lock()) {
            self->wifi_connected_ = true;
            copy_str(self->esp_ip_.data(), self->esp_ip_.size(), ip_buf);
            self->unlock();
        }
        ESP_LOGI(TAG, "Wi-Fi connected, ESP32 LAN IP: %s", ip_buf);
        self->log_lan_access_info();

        if (self->mqtt_client_ == nullptr) {
            esp_err_t err = self->start_mqtt();
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Failed to start MQTT client: %s", esp_err_to_name(err));
            }
        }
    }
}

esp_err_t MqttDashboard::init_wifi() {
    if (cfg_.wifi_ssid == nullptr || cfg_.wifi_ssid[0] == '\0') {
        ESP_LOGE(TAG, "wifi_ssid must not be empty when manage_wifi=true");
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        return err;
    }

    err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    sta_netif_ = esp_netif_create_default_wifi_sta();

    wifi_init_config_t wifi_init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&wifi_init_cfg);
    if (err != ESP_OK) {
        return err;
    }

    err = esp_event_handler_instance_register(WIFI_EVENT,
                                              ESP_EVENT_ANY_ID,
                                              &MqttDashboard::wifi_event_handler,
                                              this,
                                              &wifi_evt_instance_);
    if (err != ESP_OK) {
        return err;
    }

    err = esp_event_handler_instance_register(IP_EVENT,
                                              IP_EVENT_STA_GOT_IP,
                                              &MqttDashboard::wifi_event_handler,
                                              this,
                                              &ip_evt_instance_);
    if (err != ESP_OK) {
        return err;
    }

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        return err;
    }

    wifi_config_t sta_cfg{};
    copy_str(reinterpret_cast<char*>(sta_cfg.sta.ssid), sizeof(sta_cfg.sta.ssid), cfg_.wifi_ssid);
    if (cfg_.wifi_password != nullptr && cfg_.wifi_password[0] != '\0') {
        copy_str(reinterpret_cast<char*>(sta_cfg.sta.password),
                 sizeof(sta_cfg.sta.password),
                 cfg_.wifi_password);
        sta_cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        sta_cfg.sta.threshold.authmode = WIFI_AUTH_OPEN;
    }

    err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
    if (err != ESP_OK) {
        return err;
    }

    err = esp_wifi_start();
    if (err != ESP_OK) {
        return err;
    }

    wifi_started_ = true;
    return ESP_OK;
}

void MqttDashboard::deinit_wifi() {
    if (!wifi_started_) {
        return;
    }

    esp_wifi_stop();
    if (wifi_evt_instance_ != nullptr) {
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_evt_instance_);
        wifi_evt_instance_ = nullptr;
    }
    if (ip_evt_instance_ != nullptr) {
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_evt_instance_);
        ip_evt_instance_ = nullptr;
    }
    esp_wifi_deinit();

    if (sta_netif_ != nullptr) {
        esp_netif_destroy_default_wifi(sta_netif_);
        sta_netif_ = nullptr;
    }

    wifi_started_ = false;
    wifi_connected_ = false;
}

esp_err_t MqttDashboard::start_mqtt() {
    if (mqtt_client_ != nullptr) {
        return ESP_OK;
    }

    if (cfg_.client_id != nullptr && cfg_.client_id[0] != '\0') {
        copy_str(client_id_.data(), client_id_.size(), cfg_.client_id);
    } else {
        uint8_t mac[6]{};
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        std::snprintf(client_id_.data(),
                      client_id_.size(),
                      "esp32_parking_%02X%02X%02X",
                      mac[3], mac[4], mac[5]);
    }

    esp_mqtt_client_config_t mqtt_cfg{};
    mqtt_cfg.broker.address.uri = cfg_.broker_uri;
    mqtt_cfg.credentials.client_id = client_id_.data();
    if (cfg_.username != nullptr && cfg_.username[0] != '\0') {
        mqtt_cfg.credentials.username = cfg_.username;
    }
    if (cfg_.password != nullptr && cfg_.password[0] != '\0') {
        mqtt_cfg.credentials.authentication.password = cfg_.password;
    }

    // Last Will and Testament (LWT): tự báo "offline" nếu ESP32 mất kết nối đột ngột
    mqtt_cfg.session.keepalive = 30;
    mqtt_cfg.session.last_will.topic = topic_online_.data();
    mqtt_cfg.session.last_will.msg = "offline";
    mqtt_cfg.session.last_will.msg_len = 7;
    mqtt_cfg.session.last_will.qos = 1;
    mqtt_cfg.session.last_will.retain = 1;

    mqtt_client_ = esp_mqtt_client_init(&mqtt_cfg);
    if (mqtt_client_ == nullptr) {
        return ESP_FAIL;
    }

    esp_err_t err = esp_mqtt_client_register_event(mqtt_client_,
                                                   MQTT_EVENT_ANY,
                                                   &MqttDashboard::mqtt_event_handler,
                                                   this);
    if (err != ESP_OK) {
        esp_mqtt_client_destroy(mqtt_client_);
        mqtt_client_ = nullptr;
        return err;
    }

    err = esp_mqtt_client_start(mqtt_client_);
    if (err != ESP_OK) {
        esp_mqtt_client_destroy(mqtt_client_);
        mqtt_client_ = nullptr;
        return err;
    }

    return ESP_OK;
}

void MqttDashboard::stop_mqtt() {
    if (mqtt_client_ != nullptr) {
        if (mqtt_connected_) {
            esp_mqtt_client_publish(mqtt_client_, topic_online_.data(), "offline", 7, 1, 1);
        }
        esp_mqtt_client_stop(mqtt_client_);
        esp_mqtt_client_destroy(mqtt_client_);
        mqtt_client_ = nullptr;
    }
    mqtt_connected_ = false;
}

void MqttDashboard::mqtt_event_handler(void* handler_args,
                                       esp_event_base_t base,
                                       int32_t event_id,
                                       void* event_data) {
    (void)base;
    auto* self = static_cast<MqttDashboard*>(handler_args);
    auto* event = static_cast<esp_mqtt_event_handle_t>(event_data);
    if (self == nullptr || event == nullptr) {
        return;
    }

    switch (static_cast<esp_mqtt_event_id_t>(event_id)) {
        case MQTT_EVENT_CONNECTED:
            self->handle_mqtt_connected();
            break;

        case MQTT_EVENT_DISCONNECTED:
            if (self->lock()) {
                self->mqtt_connected_ = false;
                self->unlock();
            }
            ESP_LOGW(TAG, "MQTT disconnected");
            break;

        case MQTT_EVENT_DATA:
            if (event->topic != nullptr && event->topic_len > 0) {
                self->handle_mqtt_message(event->topic,
                                          static_cast<size_t>(event->topic_len),
                                          event->data,
                                          static_cast<size_t>(event->data_len));
            }
            break;

        case MQTT_EVENT_ERROR:
            ESP_LOGE(TAG, "MQTT transport/protocol error");
            break;

        default:
            break;
    }
}

void MqttDashboard::handle_mqtt_connected() {
    if (lock()) {
        mqtt_connected_ = true;
        unlock();
    }

    ESP_LOGI(TAG, "MQTT connected as %s", client_id_.data());
    log_lan_access_info();

    esp_mqtt_client_subscribe(mqtt_client_, topic_cmd_barrier_.data(), 1);
    esp_mqtt_client_subscribe(mqtt_client_, topic_cmd_slots_.data(), 1);
    esp_mqtt_client_subscribe(mqtt_client_, topic_cmd_cards_.data(), 1);
    esp_mqtt_client_subscribe(mqtt_client_, topic_cmd_settings_.data(), 1);

    esp_mqtt_client_publish(mqtt_client_, topic_online_.data(), "online", 6, 1, 1);
    publish_status();
    publish_cards();
}

void MqttDashboard::handle_mqtt_message(const char* topic,
                                        size_t topic_len,
                                        const char* data,
                                        size_t data_len) {
    char payload[256]{};
    const size_t copy_len = (data_len < sizeof(payload) - 1) ? data_len : (sizeof(payload) - 1);
    if (data != nullptr && copy_len > 0) {
        std::memcpy(payload, data, copy_len);
    }
    payload[copy_len] = '\0';

    auto topic_matches = [topic, topic_len](const char* expected) {
        return std::strlen(expected) == topic_len && std::memcmp(topic, expected, topic_len) == 0;
    };

    if (topic_matches(topic_cmd_barrier_.data())) {
        if (iequals(payload, "OPEN") || std::strstr(payload, "\"open\"") != nullptr ||
            std::strstr(payload, "\"OPEN\"") != nullptr) {
            handle_barrier_command(true);
        } else if (iequals(payload, "CLOSE") || std::strstr(payload, "\"close\"") != nullptr ||
                   std::strstr(payload, "\"CLOSE\"") != nullptr) {
            handle_barrier_command(false);
        }
    } else if (topic_matches(topic_cmd_slots_.data())) {
        handle_slots_command(payload);
    } else if (topic_matches(topic_cmd_cards_.data())) {
        handle_cards_command(payload);
    } else if (topic_matches(topic_cmd_settings_.data())) {
        handle_settings_command(payload);
    }
}

void MqttDashboard::handle_barrier_command(bool open) {
    BarrierCommandCallback cb = nullptr;
    void* ctx = nullptr;

    if (!lock()) return;
    cb = barrier_cb_;
    ctx = barrier_cb_ctx_;
    if (cb == nullptr) {
        has_pending_cmd_ = true;
        pending_cmd_open_ = open;
    }
    unlock();

    if (cb != nullptr) {
        cb(open, ctx);
    } else {
        publish_event(open ? "MANUAL_OPEN" : "MANUAL_CLOSE", "---", "Lenh tu MQTT Dashboard");
    }
}

void MqttDashboard::handle_slots_command(const char* json) {
    const ParkingStatus cur = get_status();
    int total = cur.total_slots;
    int occupied = cur.occupied_slots;
    int delta = 0;

    extract_json_int(json, "total_slots", &total);
    const bool has_occupied = extract_json_int(json, "occupied_slots", &occupied);
    const bool has_delta = extract_json_int(json, "delta", &delta);

    if (total < 1) total = 1;
    if (total > 200) total = 200;

    if (!has_occupied && has_delta) {
        occupied += delta;
    }
    if (occupied < 0) occupied = 0;
    if (occupied > total) occupied = total;

    set_slots(static_cast<uint8_t>(occupied), static_cast<uint8_t>(total));
}

void MqttDashboard::handle_cards_command(const char* json) {
    char action[16]{};
    char uid_str[32]{};
    char label[32]{};

    if (!extract_json_string(json, "action", action, sizeof(action)) ||
        !extract_json_string(json, "uid", uid_str, sizeof(uid_str))) {
        return;
    }
    extract_json_string(json, "label", label, sizeof(label));

    std::array<uint8_t, 4> uid{};
    if (!parse_uid(uid_str, uid)) {
        return;
    }

    if (iequals(action, "add")) {
        if (add_card(uid, label) == ESP_OK) {
            publish_cards();
            publish_event("CARD_ADDED", uid, (label[0] != '\0') ? label : "Them the hop le");
        }
    } else if (iequals(action, "remove") || iequals(action, "delete")) {
        if (remove_card(uid) == ESP_OK) {
            publish_cards();
            publish_event("CARD_REMOVED", uid, "Xoa the khoi danh sach");
        }
    }
}

void MqttDashboard::handle_settings_command(const char* json) {
    bool require_wl = false;
    if (extract_json_bool(json, "require_whitelist", &require_wl)) {
        set_whitelist_required(require_wl);
        publish_event("SETTINGS",
                      "---",
                      require_wl ? "Bat loc the Whitelist" : "Tat loc the Whitelist");
    }
}

void MqttDashboard::set_barrier_state(bool open, const char* gate_state) {
    bool changed = false;
    if (!lock()) return;
    if (status_.barrier_open != open) {
        status_.barrier_open = open;
        changed = true;
    }
    if (gate_state != nullptr && std::strcmp(status_.gate_state.data(), gate_state) != 0) {
        copy_str(status_.gate_state.data(), status_.gate_state.size(), gate_state);
        changed = true;
    }
    unlock();

    if (changed) {
        publish_status();
    }
}

void MqttDashboard::set_ir_state(bool before_car, bool after_car) {
    bool changed = false;
    if (!lock()) return;
    if (status_.ir_before != before_car || status_.ir_after != after_car) {
        status_.ir_before = before_car;
        status_.ir_after = after_car;
        changed = true;
    }
    unlock();

    if (changed) {
        publish_status();
    }
}

void MqttDashboard::set_last_uid(const std::array<uint8_t, 4>& uid) {
    char uid_buf[20]{};
    format_uid(uid, uid_buf, sizeof(uid_buf));

    bool changed = false;
    if (!lock()) return;
    if (std::strcmp(status_.last_uid.data(), uid_buf) != 0) {
        copy_str(status_.last_uid.data(), status_.last_uid.size(), uid_buf);
        changed = true;
    }
    unlock();

    if (changed) {
        publish_status();
    }
}

void MqttDashboard::set_slots(uint8_t occupied, uint8_t total) {
    const uint8_t safe_total = (total == 0) ? 1 : total;
    const uint8_t safe_occ = (occupied > safe_total) ? safe_total : occupied;

    bool changed = false;
    if (!lock()) return;
    if (status_.total_slots != safe_total || status_.occupied_slots != safe_occ) {
        status_.total_slots = safe_total;
        status_.occupied_slots = safe_occ;
        changed = true;
    }
    unlock();

    if (changed) {
        publish_status();
    }
}

void MqttDashboard::increment_occupied() {
    bool changed = false;
    if (!lock()) return;
    if (status_.occupied_slots < status_.total_slots) {
        ++status_.occupied_slots;
        changed = true;
    }
    unlock();

    if (changed) {
        publish_status();
    }
}

void MqttDashboard::decrement_occupied() {
    bool changed = false;
    if (!lock()) return;
    if (status_.occupied_slots > 0) {
        --status_.occupied_slots;
        changed = true;
    }
    unlock();

    if (changed) {
        publish_status();
    }
}

ParkingStatus MqttDashboard::get_status() const {
    ParkingStatus copy{};
    if (!lock()) return copy;
    copy = status_;
    unlock();
    return copy;
}

esp_err_t MqttDashboard::publish_status() {
    if (!is_mqtt_connected() || mqtt_client_ == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }

    const ParkingStatus st = get_status();
    char gate_esc[48]{};
    char uid_esc[40]{};
    escape_json_string(st.gate_state.data(), gate_esc, sizeof(gate_esc));
    escape_json_string(st.last_uid.data(), uid_esc, sizeof(uid_esc));

    const uint8_t free_slots =
        (st.total_slots >= st.occupied_slots) ? (st.total_slots - st.occupied_slots) : 0;
    const long long uptime_s = static_cast<long long>(esp_timer_get_time() / 1000000LL);

    char payload[320]{};
    const int len = std::snprintf(
        payload,
        sizeof(payload),
        "{\"barrier_open\":%s,\"gate_state\":\"%s\",\"ir_before\":%s,\"ir_after\":%s,"
        "\"total_slots\":%u,\"occupied_slots\":%u,\"free_slots\":%u,"
        "\"require_whitelist\":%s,\"last_uid\":\"%s\",\"uptime_s\":%lld}",
        st.barrier_open ? "true" : "false",
        gate_esc,
        st.ir_before ? "true" : "false",
        st.ir_after ? "true" : "false",
        static_cast<unsigned>(st.total_slots),
        static_cast<unsigned>(st.occupied_slots),
        static_cast<unsigned>(free_slots),
        st.require_whitelist ? "true" : "false",
        uid_esc,
        uptime_s);

    const int msg_id = esp_mqtt_client_publish(mqtt_client_,
                                               topic_status_.data(),
                                               payload,
                                               len,
                                               0,
                                               1);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t MqttDashboard::publish_event(const char* event, const char* uid, const char* note) {
    if (!is_mqtt_connected() || mqtt_client_ == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }

    char evt_esc[48]{};
    char uid_esc[40]{};
    char note_esc[96]{};
    escape_json_string((event != nullptr) ? event : "INFO", evt_esc, sizeof(evt_esc));
    escape_json_string((uid != nullptr && uid[0] != '\0') ? uid : "---", uid_esc, sizeof(uid_esc));
    escape_json_string((note != nullptr) ? note : "", note_esc, sizeof(note_esc));

    const long long uptime_s = static_cast<long long>(esp_timer_get_time() / 1000000LL);
    char payload[256]{};
    const int len = std::snprintf(
        payload,
        sizeof(payload),
        "{\"uptime_s\":%lld,\"event\":\"%s\",\"uid\":\"%s\",\"note\":\"%s\"}",
        uptime_s,
        evt_esc,
        uid_esc,
        note_esc);

    const int msg_id = esp_mqtt_client_publish(mqtt_client_,
                                               topic_event_.data(),
                                               payload,
                                               len,
                                               1,
                                               0);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t MqttDashboard::publish_event(const char* event,
                                       const std::array<uint8_t, 4>& uid,
                                       const char* note) {
    char uid_buf[20]{};
    format_uid(uid, uid_buf, sizeof(uid_buf));
    return publish_event(event, uid_buf, note);
}

esp_err_t MqttDashboard::publish_cards() {
    if (!is_mqtt_connected() || mqtt_client_ == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }

    std::string json;
    json.reserve(512);
    json += "{\"cards\":[";

    if (lock()) {
        bool first = true;
        for (const auto& card : cards_) {
            if (!card.active) continue;

            char uid_buf[20]{};
            char label_esc[64]{};
            format_uid(card.uid, uid_buf, sizeof(uid_buf));
            escape_json_string(card.label.data(), label_esc, sizeof(label_esc));

            char item[128]{};
            std::snprintf(item,
                          sizeof(item),
                          "%s{\"uid\":\"%s\",\"label\":\"%s\"}",
                          first ? "" : ",",
                          uid_buf,
                          label_esc);
            json += item;
            first = false;
        }
        unlock();
    }

    json += "]}";
    const int msg_id = esp_mqtt_client_publish(mqtt_client_,
                                               topic_cards_.data(),
                                               json.c_str(),
                                               static_cast<int>(json.size()),
                                               1,
                                               1);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t MqttDashboard::add_card(const std::array<uint8_t, 4>& uid, const char* label) {
    if (!lock()) return ESP_ERR_TIMEOUT;

    for (auto& card : cards_) {
        if (card.active && card.uid == uid) {
            copy_str(card.label.data(), card.label.size(), (label != nullptr) ? label : "");
            unlock();
            return ESP_OK;
        }
    }

    for (auto& card : cards_) {
        if (!card.active) {
            card.uid = uid;
            copy_str(card.label.data(), card.label.size(), (label != nullptr) ? label : "");
            card.active = true;
            unlock();
            return ESP_OK;
        }
    }

    unlock();
    return ESP_ERR_NO_MEM;
}

esp_err_t MqttDashboard::remove_card(const std::array<uint8_t, 4>& uid) {
    if (!lock()) return ESP_ERR_TIMEOUT;

    for (auto& card : cards_) {
        if (card.active && card.uid == uid) {
            card.active = false;
            card.uid.fill(0);
            card.label[0] = '\0';
            unlock();
            return ESP_OK;
        }
    }

    unlock();
    return ESP_ERR_NOT_FOUND;
}

bool MqttDashboard::is_card_authorized(const std::array<uint8_t, 4>& uid) const {
    if (!lock()) return false;

    if (!status_.require_whitelist) {
        unlock();
        return true;
    }

    bool found = false;
    for (const auto& card : cards_) {
        if (card.active && card.uid == uid) {
            found = true;
            break;
        }
    }

    unlock();
    return found;
}

bool MqttDashboard::is_whitelist_required() const {
    if (!lock()) return false;
    const bool req = status_.require_whitelist;
    unlock();
    return req;
}

void MqttDashboard::set_whitelist_required(bool required) {
    bool changed = false;
    if (!lock()) return;
    if (status_.require_whitelist != required) {
        status_.require_whitelist = required;
        changed = true;
    }
    unlock();

    if (changed) {
        publish_status();
    }
}

size_t MqttDashboard::card_count() const {
    if (!lock()) return 0;
    size_t count = 0;
    for (const auto& card : cards_) {
        if (card.active) {
            ++count;
        }
    }
    unlock();
    return count;
}

void MqttDashboard::set_barrier_callback(BarrierCommandCallback cb, void* user_ctx) {
    if (!lock()) return;
    barrier_cb_ = cb;
    barrier_cb_ctx_ = user_ctx;
    unlock();
}

bool MqttDashboard::take_pending_command(bool* out_open) {
    if (out_open == nullptr || !lock()) {
        return false;
    }
    const bool has_cmd = has_pending_cmd_;
    if (has_cmd) {
        *out_open = pending_cmd_open_;
        has_pending_cmd_ = false;
    }
    unlock();
    return has_cmd;
}

bool MqttDashboard::extract_json_string(const char* json,
                                        const char* key,
                                        char* out_val,
                                        size_t out_size) {
    if (json == nullptr || key == nullptr || out_val == nullptr || out_size == 0) {
        return false;
    }

    char pattern[64]{};
    std::snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char* p = std::strstr(json, pattern);
    if (p == nullptr) {
        return false;
    }
    p += std::strlen(pattern);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (*p != ':') return false;
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (*p != '"') return false;
    ++p;

    size_t j = 0;
    while (*p != '\0' && *p != '"' && j + 1 < out_size) {
        if (*p == '\\' && p[1] != '\0') {
            ++p;
        }
        out_val[j++] = *p++;
    }
    out_val[j] = '\0';
    return (*p == '"');
}

bool MqttDashboard::extract_json_int(const char* json, const char* key, int* out_val) {
    if (json == nullptr || key == nullptr || out_val == nullptr) {
        return false;
    }

    char pattern[64]{};
    std::snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char* p = std::strstr(json, pattern);
    if (p == nullptr) {
        return false;
    }
    p += std::strlen(pattern);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (*p != ':') return false;
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;

    char* end = nullptr;
    const long val = std::strtol(p, &end, 10);
    if (end == p) {
        return false;
    }
    *out_val = static_cast<int>(val);
    return true;
}

bool MqttDashboard::extract_json_bool(const char* json, const char* key, bool* out_val) {
    if (json == nullptr || key == nullptr || out_val == nullptr) {
        return false;
    }

    char pattern[64]{};
    std::snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char* p = std::strstr(json, pattern);
    if (p == nullptr) {
        return false;
    }
    p += std::strlen(pattern);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (*p != ':') return false;
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;

    if (std::strncmp(p, "true", 4) == 0) {
        *out_val = true;
        return true;
    }
    if (std::strncmp(p, "false", 5) == 0) {
        *out_val = false;
        return true;
    }
    return false;
}
