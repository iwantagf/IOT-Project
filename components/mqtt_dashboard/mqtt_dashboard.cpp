#include "mqtt_dashboard.hpp"

#include <cctype>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace {

constexpr const char* TAG = "MQTT_DASH";
constexpr const char* NVS_NAMESPACE = "parking_cfg";
constexpr const char* DEFAULT_ADMIN_SHA256 =
    "8c6976e5b5410415bde908bd4dee15dfb167a9c873fc4bb8a81f6f2ab448a918";
constexpr int64_t HEARTBEAT_INTERVAL_MS = 15000;
constexpr int64_t WIFI_RETRY_INTERVAL_MS = 10000;
constexpr int64_t BROKER_FAILOVER_COOLDOWN_MS = 15000;
constexpr uint8_t FAILOVER_DISCONNECT_THRESHOLD = 3;

inline uint32_t rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32U - n));
}

void compute_sha256_bytes(const uint8_t* data, size_t len, uint8_t out_hash[32]) {
    static constexpr uint32_t K[64] = {
        0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
        0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
        0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
        0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
        0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
        0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
        0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
        0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
        0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
        0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
        0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
        0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
        0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
        0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
        0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
        0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
    };

    uint32_t h[8] = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
    };

    auto process_block = [&h](const uint8_t block[64]) {
        uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(block[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];

        for (int i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = hh + S1 + ch + K[i] + w[i];
            const uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = S0 + maj;

            hh = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    };

    size_t offset = 0;
    while (len - offset >= 64) {
        process_block(data + offset);
        offset += 64;
    }

    uint8_t tail[128]{};
    const size_t rem = len - offset;
    if (rem > 0 && data != nullptr) {
        std::memcpy(tail, data + offset, rem);
    }
    tail[rem] = 0x80U;

    const size_t total_tail = (rem < 56) ? 64 : 128;
    const uint64_t bit_len = static_cast<uint64_t>(len) * 8ULL;
    for (int i = 0; i < 8; ++i) {
        tail[total_tail - 1 - i] = static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFU);
    }

    process_block(tail);
    if (total_tail == 128) {
        process_block(tail + 64);
    }

    for (int i = 0; i < 8; ++i) {
        out_hash[i * 4] = static_cast<uint8_t>((h[i] >> 24) & 0xFFU);
        out_hash[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 16) & 0xFFU);
        out_hash[i * 4 + 2] = static_cast<uint8_t>((h[i] >> 8) & 0xFFU);
        out_hash[i * 4 + 3] = static_cast<uint8_t>(h[i] & 0xFFU);
    }
}

void copy_lower_hex(char dst[65], const char* src) {
    for (size_t i = 0; i < 64; ++i) {
        dst[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(src[i])));
    }
    dst[64] = '\0';
}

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

uint32_t clamp_u32(uint32_t v, uint32_t lo, uint32_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

}  // namespace

MqttDashboard::MqttDashboard(const MqttDashboardConfig& cfg) : cfg_(cfg) {
    status_.total_slots = (cfg_.total_slots == 0) ? 1 : cfg_.total_slots;
    status_.occupied_slots = 0;
    status_.require_whitelist = cfg_.require_whitelist;
    status_.auth_required = cfg_.require_cmd_auth;
    status_.gate_mode = cfg_.gate_mode;
    status_.close_delay_ms = clamp_u32(cfg_.close_delay_ms, MIN_CLOSE_DELAY_MS, MAX_CLOSE_DELAY_MS);
    status_.no_pass_timeout_ms =
        clamp_u32(cfg_.no_pass_timeout_ms, MIN_NO_PASS_TIMEOUT_MS, MAX_NO_PASS_TIMEOUT_MS);
    status_.active_broker_index = 0;
    status_.offline_queue_count = 0;
    status_.tls_enabled = (cfg_.broker_uri != nullptr &&
                           std::strncmp(cfg_.broker_uri, "mqtts://", 8) == 0);
    status_.hmac_enabled = (cfg_.hmac_secret != nullptr && cfg_.hmac_secret[0] != '\0');
    copy_str(status_.gate_state.data(), status_.gate_state.size(), "IDLE");
    copy_str(status_.last_uid.data(), status_.last_uid.size(), "---");

    if (is_valid_sha256_hex(cfg_.admin_user_sha256)) {
        copy_lower_hex(admin_user_hash_.data(), cfg_.admin_user_sha256);
    } else {
        copy_lower_hex(admin_user_hash_.data(), DEFAULT_ADMIN_SHA256);
    }
    if (is_valid_sha256_hex(cfg_.admin_pass_sha256)) {
        copy_lower_hex(admin_pass_hash_.data(), cfg_.admin_pass_sha256);
    } else {
        copy_lower_hex(admin_pass_hash_.data(), DEFAULT_ADMIN_SHA256);
    }

    const char* prefix = (cfg_.topic_prefix != nullptr && cfg_.topic_prefix[0] != '\0')
                             ? cfg_.topic_prefix
                             : "smart_parking/gate1";
    copy_str(topic_prefix_.data(), topic_prefix_.size(), prefix);

    build_topic(topic_prefix_.data(), "online", topic_online_.data(), topic_online_.size());
    build_topic(topic_prefix_.data(), "status", topic_status_.data(), topic_status_.size());
    build_topic(topic_prefix_.data(), "event", topic_event_.data(), topic_event_.size());
    build_topic(topic_prefix_.data(), "cards", topic_cards_.data(), topic_cards_.size());
    build_topic(topic_prefix_.data(), "parked", topic_parked_.data(), topic_parked_.size());
    build_topic(topic_prefix_.data(), "env", topic_env_.data(), topic_env_.size());
    build_topic(topic_prefix_.data(), "guard/status", topic_guard_status_.data(), topic_guard_status_.size());
    build_topic(topic_prefix_.data(), "guard/parked", topic_guard_parked_.data(), topic_guard_parked_.size());
    build_topic(topic_prefix_.data(), "auth_res", topic_auth_res_.data(), topic_auth_res_.size());
    build_topic(topic_prefix_.data(), "cmd/barrier", topic_cmd_barrier_.data(), topic_cmd_barrier_.size());
    build_topic(topic_prefix_.data(), "cmd/slots", topic_cmd_slots_.data(), topic_cmd_slots_.size());
    build_topic(topic_prefix_.data(), "cmd/cards", topic_cmd_cards_.data(), topic_cmd_cards_.size());
    build_topic(topic_prefix_.data(), "cmd/settings", topic_cmd_settings_.data(), topic_cmd_settings_.size());
    build_topic(topic_prefix_.data(), "cmd/relay", topic_cmd_relay_.data(), topic_cmd_relay_.size());
    build_topic(topic_prefix_.data(), "cmd/system", topic_cmd_system_.data(), topic_cmd_system_.size());
    build_topic(topic_prefix_.data(), "cmd/auth", topic_cmd_auth_.data(), topic_cmd_auth_.size());
    build_topic(topic_prefix_.data(), "cmd/reserve", topic_cmd_reserve_.data(), topic_cmd_reserve_.size());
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

void MqttDashboard::sha256_hex(const char* input, char out_hex[65]) {
    if (out_hex == nullptr) {
        return;
    }
    const char* str = (input != nullptr) ? input : "";
    uint8_t digest[32]{};
    compute_sha256_bytes(reinterpret_cast<const uint8_t*>(str), std::strlen(str), digest);

    static constexpr char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        out_hex[i * 2] = kHex[(digest[i] >> 4) & 0x0F];
        out_hex[i * 2 + 1] = kHex[digest[i] & 0x0F];
    }
    out_hex[64] = '\0';
}

void MqttDashboard::compute_pin_hash(const std::array<uint8_t, 4>& uid,
                                     const char* pin,
                                     char out_hex[17]) {
    if (out_hex == nullptr) return;
    char uid_str[20]{};
    format_uid(uid, uid_str, sizeof(uid_str));
    char combined[64]{};
    const char* safe_pin = (pin != nullptr && pin[0] != '\0') ? pin : "1234";
    std::snprintf(combined, sizeof(combined), "%s:%s", uid_str, safe_pin);
    char full_hex[65]{};
    sha256_hex(combined, full_hex);
    std::memcpy(out_hex, full_hex, 16);
    out_hex[16] = '\0';
}

void MqttDashboard::compute_event_tag(const char* secret,
                                      int64_t uptime_s,
                                      const char* event,
                                      const char* uid,
                                      char out_hex[17]) {
    if (out_hex == nullptr) return;
    if (secret == nullptr || secret[0] == '\0') {
        copy_str(out_hex, 17, "none");
        return;
    }
    char buf[192]{};
    std::snprintf(buf, sizeof(buf), "%s|%lld|%s|%s",
                  secret,
                  static_cast<long long>(uptime_s),
                  (event != nullptr) ? event : "",
                  (uid != nullptr) ? uid : "");
    char full_hex[65]{};
    sha256_hex(buf, full_hex);
    std::memcpy(out_hex, full_hex, 16);
    out_hex[16] = '\0';
}

bool MqttDashboard::is_valid_sha256_hex(const char* hex) {
    if (hex == nullptr) {
        return false;
    }
    size_t len = 0;
    while (hex[len] != '\0') {
        if (hex_nibble(hex[len]) < 0) {
            return false;
        }
        ++len;
        if (len > 64) {
            return false;
        }
    }
    return len == 64;
}

bool MqttDashboard::constant_time_equals(const char* a, const char* b) {
    if (a == nullptr || b == nullptr) {
        return false;
    }
    const size_t la = std::strlen(a);
    const size_t lb = std::strlen(b);
    if (la != lb) {
        return false;
    }
    unsigned char diff = 0;
    for (size_t i = 0; i < la; ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}

bool MqttDashboard::verify_admin_hashes(const char* user_sha256, const char* pass_sha256) const {
    if (!is_valid_sha256_hex(user_sha256) || !is_valid_sha256_hex(pass_sha256)) {
        return false;
    }
    char norm_u[65]{};
    char norm_p[65]{};
    copy_lower_hex(norm_u, user_sha256);
    copy_lower_hex(norm_p, pass_sha256);

    if (!lock()) {
        return false;
    }
    const bool ok = constant_time_equals(norm_u, admin_user_hash_.data()) &&
                    constant_time_equals(norm_p, admin_pass_hash_.data());
    unlock();
    return ok;
}

bool MqttDashboard::verify_admin_credentials(const char* username, const char* password) const {
    if (username == nullptr || password == nullptr) {
        return false;
    }
    char u_hex[65]{};
    char p_hex[65]{};
    sha256_hex(username, u_hex);
    sha256_hex(password, p_hex);
    return verify_admin_hashes(u_hex, p_hex);
}

esp_err_t MqttDashboard::update_admin_hashes(const char* new_user_sha256,
                                             const char* new_pass_sha256) {
    if (!is_valid_sha256_hex(new_user_sha256) || !is_valid_sha256_hex(new_pass_sha256)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!lock()) {
        return ESP_ERR_TIMEOUT;
    }
    copy_lower_hex(admin_user_hash_.data(), new_user_sha256);
    copy_lower_hex(admin_pass_hash_.data(), new_pass_sha256);
    unlock();

    save_auth_to_nvs();
    return ESP_OK;
}

const char* MqttDashboard::gate_mode_to_str(GateOperatingMode mode) {
    switch (mode) {
        case GateOperatingMode::HOLD_OPEN:
            return "HOLD_OPEN";
        case GateOperatingMode::LOCKED:
            return "LOCKED";
        case GateOperatingMode::AUTO:
        default:
            return "AUTO";
    }
}

bool MqttDashboard::parse_gate_mode(const char* str, GateOperatingMode* out_mode) {
    if (str == nullptr || out_mode == nullptr) {
        return false;
    }
    if (iequals(str, "AUTO")) {
        *out_mode = GateOperatingMode::AUTO;
        return true;
    }
    if (iequals(str, "HOLD_OPEN") || iequals(str, "OPEN") || iequals(str, "FREE")) {
        *out_mode = GateOperatingMode::HOLD_OPEN;
        return true;
    }
    if (iequals(str, "LOCKED") || iequals(str, "LOCK") || iequals(str, "MAINTENANCE")) {
        *out_mode = GateOperatingMode::LOCKED;
        return true;
    }
    return false;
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

void MqttDashboard::init_nvs_and_load() {
    if (!cfg_.enable_nvs_persistence) {
        return;
    }

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "NVS init failed (%s) - persistence disabled", esp_err_to_name(err));
        return;
    }

    nvs_handle_t handle = 0;
    err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "NVS open failed (%s)", esp_err_to_name(err));
        return;
    }

    nvs_ready_ = true;

    uint8_t total = status_.total_slots;
    uint8_t occ = status_.occupied_slots;
    uint8_t req_wl = status_.require_whitelist ? 1 : 0;
    uint8_t mode_u8 = static_cast<uint8_t>(status_.gate_mode);
    uint32_t close_ms = status_.close_delay_ms;
    uint32_t timeout_ms = status_.no_pass_timeout_ms;

    const bool has_total = (nvs_get_u8(handle, "total_slots", &total) == ESP_OK);
    const bool has_occ = (nvs_get_u8(handle, "occ_slots", &occ) == ESP_OK);
    const bool has_wl = (nvs_get_u8(handle, "req_wl", &req_wl) == ESP_OK);
    const bool has_mode = (nvs_get_u8(handle, "gate_mode", &mode_u8) == ESP_OK);
    const bool has_close = (nvs_get_u32(handle, "close_ms", &close_ms) == ESP_OK);
    const bool has_timeout = (nvs_get_u32(handle, "timeout_ms", &timeout_ms) == ESP_OK);

    std::array<AuthorizedCard, MAX_CARDS> loaded_cards{};
    size_t blob_len = sizeof(loaded_cards);
    const bool has_cards =
        (nvs_get_blob(handle, "cards", loaded_cards.data(), &blob_len) == ESP_OK &&
         blob_len == sizeof(loaded_cards));

    char loaded_u_hash[65]{};
    size_t u_len = sizeof(loaded_u_hash);
    const bool has_u_hash =
        (nvs_get_str(handle, "adm_u_h", loaded_u_hash, &u_len) == ESP_OK &&
         is_valid_sha256_hex(loaded_u_hash));

    char loaded_p_hash[65]{};
    size_t p_len = sizeof(loaded_p_hash);
    const bool has_p_hash =
        (nvs_get_str(handle, "adm_p_h", loaded_p_hash, &p_len) == ESP_OK &&
         is_valid_sha256_hex(loaded_p_hash));

    struct NvsOfflineBlob {
        uint32_t head;
        uint32_t count;
        BufferedEvent events[MAX_OFFLINE_EVENTS];
    };
    NvsOfflineBlob loaded_offline{};
    size_t off_len = sizeof(loaded_offline);
    const bool has_offline =
        (nvs_get_blob(handle, "off_evts", &loaded_offline, &off_len) == ESP_OK &&
         off_len == sizeof(loaded_offline) &&
         loaded_offline.count <= MAX_OFFLINE_EVENTS &&
         loaded_offline.head < MAX_OFFLINE_EVENTS);

    nvs_close(handle);

    if (lock()) {
        if (has_total) {
            status_.total_slots = (total == 0) ? 1 : ((total > 200) ? 200 : total);
        }
        // Số xe đang đỗ (occupied_slots) giữ thuần trên RAM theo thiết kế vận hành
        (void)has_occ;
        (void)occ;
        if (has_wl) {
            status_.require_whitelist = (req_wl != 0);
        }
        if (has_mode && mode_u8 <= static_cast<uint8_t>(GateOperatingMode::LOCKED)) {
            status_.gate_mode = static_cast<GateOperatingMode>(mode_u8);
        }
        if (has_close) {
            status_.close_delay_ms = clamp_u32(close_ms, MIN_CLOSE_DELAY_MS, MAX_CLOSE_DELAY_MS);
        }
        if (has_timeout) {
            status_.no_pass_timeout_ms =
                clamp_u32(timeout_ms, MIN_NO_PASS_TIMEOUT_MS, MAX_NO_PASS_TIMEOUT_MS);
        }
        if (has_cards) {
            cards_ = loaded_cards;
        }
        if (has_u_hash) {
            copy_lower_hex(admin_user_hash_.data(), loaded_u_hash);
        }
        if (has_p_hash) {
            copy_lower_hex(admin_pass_hash_.data(), loaded_p_hash);
        }
        if (has_offline) {
            offline_head_ = loaded_offline.head;
            offline_count_ = loaded_offline.count;
            for (size_t i = 0; i < MAX_OFFLINE_EVENTS; ++i) {
                offline_events_[i] = loaded_offline.events[i];
            }
            status_.offline_queue_count = static_cast<uint8_t>(offline_count_);
        }
        unlock();
    }

    ESP_LOGI(TAG,
             "NVS restored: total=%u (live slots in RAM), wl=%s, mode=%s, cards=%u, offline_q=%u",
             static_cast<unsigned>(status_.total_slots),
             status_.require_whitelist ? "ON" : "OFF",
             gate_mode_to_str(status_.gate_mode),
             static_cast<unsigned>(card_count()),
             static_cast<unsigned>(offline_event_count()));
}

void MqttDashboard::save_config_to_nvs() {
    if (!nvs_ready_) {
        return;
    }

    const ParkingStatus st = get_status();
    nvs_handle_t handle = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }

    nvs_set_u8(handle, "total_slots", st.total_slots);
    nvs_set_u8(handle, "req_wl", st.require_whitelist ? 1 : 0);
    nvs_set_u8(handle, "gate_mode", static_cast<uint8_t>(st.gate_mode));
    nvs_set_u32(handle, "close_ms", st.close_delay_ms);
    nvs_set_u32(handle, "timeout_ms", st.no_pass_timeout_ms);
    nvs_commit(handle);
    nvs_close(handle);
}

void MqttDashboard::save_offline_to_nvs() {
    if (!nvs_ready_) {
        return;
    }

    struct NvsOfflineBlob {
        uint32_t head;
        uint32_t count;
        BufferedEvent events[MAX_OFFLINE_EVENTS];
    };
    NvsOfflineBlob blob{};
    if (lock()) {
        blob.head = static_cast<uint32_t>(offline_head_);
        blob.count = static_cast<uint32_t>(offline_count_);
        for (size_t i = 0; i < MAX_OFFLINE_EVENTS; ++i) {
            blob.events[i] = offline_events_[i];
        }
        unlock();
    }

    nvs_handle_t handle = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    nvs_set_blob(handle, "off_evts", &blob, sizeof(blob));
    nvs_commit(handle);
    nvs_close(handle);
}

void MqttDashboard::save_cards_to_nvs() {
    if (!nvs_ready_) {
        return;
    }

    std::array<AuthorizedCard, MAX_CARDS> snapshot{};
    if (!lock()) {
        return;
    }
    snapshot = cards_;
    unlock();

    nvs_handle_t handle = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }

    nvs_set_blob(handle, "cards", snapshot.data(), sizeof(snapshot));
    nvs_commit(handle);
    nvs_close(handle);
}

void MqttDashboard::save_auth_to_nvs() {
    if (!nvs_ready_) {
        return;
    }

    char u_hash[65]{};
    char p_hash[65]{};
    if (!lock()) {
        return;
    }
    std::memcpy(u_hash, admin_user_hash_.data(), sizeof(u_hash));
    std::memcpy(p_hash, admin_pass_hash_.data(), sizeof(p_hash));
    unlock();

    nvs_handle_t handle = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }

    nvs_set_str(handle, "adm_u_h", u_hash);
    nvs_set_str(handle, "adm_p_h", p_hash);
    nvs_commit(handle);
    nvs_close(handle);
}

bool MqttDashboard::verify_command_auth(const char* json) const {
    if (!cfg_.require_cmd_auth) {
        return true;
    }
    if (json == nullptr || json[0] == '\0') {
        return false;
    }

    // Ưu tiên so sánh trực tiếp cặp SHA-256 hex (auth_user / auth_pass) từ Dashboard
    char auth_u[80]{};
    char auth_p[80]{};
    if (extract_json_string(json, "auth_user", auth_u, sizeof(auth_u)) &&
        extract_json_string(json, "auth_pass", auth_p, sizeof(auth_p))) {
        return verify_admin_hashes(auth_u, auth_p);
    }

    // Hỗ trợ fallback cho CLI mosquitto_pub truyền username/password (băm SHA-256 trước khi đối chiếu)
    char plain_u[64]{};
    char plain_p[64]{};
    if (extract_json_string(json, "username", plain_u, sizeof(plain_u)) &&
        extract_json_string(json, "password", plain_p, sizeof(plain_p))) {
        return verify_admin_credentials(plain_u, plain_p);
    }

    return false;
}

void MqttDashboard::publish_auth_result(const char* req_id,
                                        const char* action,
                                        bool ok,
                                        const char* error) {
    if (!is_mqtt_connected() || mqtt_client_ == nullptr) {
        return;
    }

    char req_esc[48]{};
    char act_esc[32]{};
    char err_esc[64]{};
    escape_json_string((req_id != nullptr) ? req_id : "", req_esc, sizeof(req_esc));
    escape_json_string((action != nullptr) ? action : "verify", act_esc, sizeof(act_esc));
    escape_json_string((error != nullptr) ? error : "", err_esc, sizeof(err_esc));

    char payload[220]{};
    const int len = std::snprintf(
        payload,
        sizeof(payload),
        "{\"req_id\":\"%s\",\"action\":\"%s\",\"ok\":%s,\"error\":\"%s\"}",
        req_esc,
        act_esc,
        ok ? "true" : "false",
        err_esc);

    esp_mqtt_client_publish(mqtt_client_, topic_auth_res_.data(), payload, len, 1, 0);
}

bool MqttDashboard::has_backup_broker() const {
    return cfg_.backup_broker_uri != nullptr && cfg_.backup_broker_uri[0] != '\0' &&
           cfg_.broker_uri != nullptr && std::strcmp(cfg_.backup_broker_uri, cfg_.broker_uri) != 0;
}

const char* MqttDashboard::current_broker_uri_unlocked() const {
    if (active_broker_index_ == 1 && has_backup_broker()) {
        return cfg_.backup_broker_uri;
    }
    return cfg_.broker_uri;
}

void MqttDashboard::maybe_failover_broker() {
    if (!has_backup_broker() || mqtt_client_ == nullptr) {
        return;
    }

    const int64_t now_ms = esp_timer_get_time() / 1000;
    const char* next_uri = nullptr;
    uint8_t next_idx = 0;

    if (!lock()) {
        return;
    }
    if ((now_ms - last_mqtt_failover_ms_) < BROKER_FAILOVER_COOLDOWN_MS) {
        unlock();
        return;
    }
    active_broker_index_ = (active_broker_index_ == 0) ? 1 : 0;
    status_.active_broker_index = active_broker_index_;
    consecutive_disconnects_ = 0;
    last_mqtt_failover_ms_ = now_ms;
    next_idx = active_broker_index_;
    next_uri = current_broker_uri_unlocked();
    unlock();

    if (next_uri != nullptr && next_uri[0] != '\0') {
        ESP_LOGW(TAG, "Server failover -> switching MQTT broker to [%s] %s",
                 next_idx == 1 ? "BACKUP" : "PRIMARY", next_uri);
        esp_mqtt_client_set_uri(mqtt_client_, next_uri);
    }
}

void MqttDashboard::queue_offline_event(const char* event,
                                        const char* uid,
                                        const char* note,
                                        int64_t uptime_s) {
    if (!lock()) {
        return;
    }

    size_t write_idx = 0;
    if (offline_count_ < MAX_OFFLINE_EVENTS) {
        write_idx = (offline_head_ + offline_count_) % MAX_OFFLINE_EVENTS;
        ++offline_count_;
    } else {
        // Ring buffer full -> overwrite oldest entry
        write_idx = offline_head_;
        offline_head_ = (offline_head_ + 1) % MAX_OFFLINE_EVENTS;
    }

    BufferedEvent& slot = offline_events_[write_idx];
    slot.uptime_s = uptime_s;
    copy_str(slot.event.data(), slot.event.size(), (event != nullptr) ? event : "INFO");
    copy_str(slot.uid.data(), slot.uid.size(), (uid != nullptr && uid[0] != '\0') ? uid : "---");
    copy_str(slot.note.data(), slot.note.size(), (note != nullptr) ? note : "");
    slot.valid = true;

    status_.offline_queue_count = static_cast<uint8_t>(offline_count_);
    unlock();
    save_offline_to_nvs();
}

void MqttDashboard::flush_offline_events() {
    if (!is_mqtt_connected() || mqtt_client_ == nullptr) {
        return;
    }

    size_t flushed = 0;
    while (true) {
        BufferedEvent item{};
        if (!lock()) {
            break;
        }
        if (offline_count_ == 0) {
            status_.offline_queue_count = 0;
            unlock();
            break;
        }
        item = offline_events_[offline_head_];
        offline_events_[offline_head_].valid = false;
        offline_head_ = (offline_head_ + 1) % MAX_OFFLINE_EVENTS;
        --offline_count_;
        status_.offline_queue_count = static_cast<uint8_t>(offline_count_);
        unlock();

        if (!item.valid) {
            continue;
        }

        char evt_esc[48]{};
        char uid_esc[40]{};
        char note_prefixed[96]{};
        char note_esc[128]{};
        escape_json_string(item.event.data(), evt_esc, sizeof(evt_esc));
        escape_json_string(item.uid.data(), uid_esc, sizeof(uid_esc));
        std::snprintf(note_prefixed, sizeof(note_prefixed), "[OFFLINE] %s", item.note.data());
        escape_json_string(note_prefixed, note_esc, sizeof(note_esc));

        char payload[288]{};
        const int len = std::snprintf(
            payload,
            sizeof(payload),
            "{\"uptime_s\":%lld,\"event\":\"%s\",\"uid\":\"%s\",\"note\":\"%s\",\"buffered\":true}",
            static_cast<long long>(item.uptime_s),
            evt_esc,
            uid_esc,
            note_esc);

        const int msg_id =
            esp_mqtt_client_publish(mqtt_client_, topic_event_.data(), payload, len, 1, 0);
        if (msg_id < 0) {
            // Re-queue if transport dropped mid-flush
            queue_offline_event(item.event.data(), item.uid.data(), item.note.data(), item.uptime_s);
            break;
        }
        ++flushed;
    }

    if (flushed > 0) {
        save_offline_to_nvs();
        ESP_LOGI(TAG, "Flushed %u buffered offline event(s) to MQTT broker",
                 static_cast<unsigned>(flushed));
    }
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

    // Load persisted slots, whitelist, and timings before connecting
    init_nvs_and_load();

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
    ESP_LOGI(TAG, "MQTT Dashboard initialized (broker=%s, backup=%s, prefix=%s)",
             cfg_.broker_uri,
             has_backup_broker() ? cfg_.backup_broker_uri : "none",
             topic_prefix_.data());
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

void MqttDashboard::poll_maintenance() {
    if (!initialized_) {
        return;
    }

    const int64_t now_ms = esp_timer_get_time() / 1000;

    // 1. Giữ kết nối Wi-Fi bền bỉ nếu router khởi động lại
    if (wifi_started_ && !is_wifi_connected()) {
        if ((now_ms - last_wifi_retry_ms_) >= WIFI_RETRY_INTERVAL_MS) {
            last_wifi_retry_ms_ = now_ms;
            ESP_LOGW(TAG, "Wi-Fi still offline -> watchdog retry connect");
            esp_wifi_connect();
        }
        return;
    }

    // 2. Nếu Wi-Fi đã có nhưng Broker sập lâu -> tự xoay sang Broker dự phòng (nếu có)
    if (!is_mqtt_connected()) {
        if (has_backup_broker() && mqtt_client_ != nullptr &&
            (now_ms - last_mqtt_failover_ms_) >= (BROKER_FAILOVER_COOLDOWN_MS * 2)) {
            maybe_failover_broker();
        }
        return;
    }

    // 3. Xả các sự kiện bị giữ lại lúc server sập & gửi heartbeat định kỳ
    if (offline_event_count() > 0) {
        flush_offline_events();
        publish_status();
    }

    if ((now_ms - last_heartbeat_ms_) >= HEARTBEAT_INTERVAL_MS) {
        last_heartbeat_ms_ = now_ms;
        publish_status();
    }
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

uint8_t MqttDashboard::active_broker_index() const {
    if (!lock()) return 0;
    const uint8_t idx = active_broker_index_;
    unlock();
    return idx;
}

size_t MqttDashboard::offline_event_count() const {
    if (!lock()) return 0;
    const size_t cnt = offline_count_;
    unlock();
    return cnt;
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

    const char* uri = (active_broker_index() == 1 && has_backup_broker())
                          ? cfg_.backup_broker_uri
                          : cfg_.broker_uri;
    if (uri == nullptr) uri = "";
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
    const uint8_t bidx = active_broker_index();

    ESP_LOGI(TAG, "==============================================");
    ESP_LOGI(TAG, "ESP32 LAN IP  : %s", esp_ip);
    ESP_LOGI(TAG, "MQTT Broker   : [%s] %s",
             bidx == 1 ? "BACKUP" : "PRIMARY",
             (bidx == 1 && has_backup_broker()) ? cfg_.backup_broker_uri : cfg_.broker_uri);
    ESP_LOGI(TAG, "Portal LAN    : %s  (Chon Role: Guard / User / Admin)", dash_url);
    ESP_LOGI(TAG, "  - Guard     : %s/guard.html", dash_url);
    ESP_LOGI(TAG, "  - User      : %s/user.html", dash_url);
    ESP_LOGI(TAG, "  - Admin     : %s/admin.html", dash_url);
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
                self->last_wifi_retry_ms_ = esp_timer_get_time() / 1000;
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
    if (cfg_.broker_cert_pem != nullptr && cfg_.broker_cert_pem[0] != '\0') {
        mqtt_cfg.broker.verification.certificate = cfg_.broker_cert_pem;
    }
    mqtt_cfg.credentials.client_id = client_id_.data();
    if (cfg_.username != nullptr && cfg_.username[0] != '\0') {
        mqtt_cfg.credentials.username = cfg_.username;
    }
    if (cfg_.password != nullptr && cfg_.password[0] != '\0') {
        mqtt_cfg.credentials.authentication.password = cfg_.password;
    }

    // Reconnect nhanh & keepalive 15s để phát hiện sập server sớm
    mqtt_cfg.network.reconnect_timeout_ms = 3000;
    mqtt_cfg.session.keepalive = 15;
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
            self->handle_mqtt_disconnected();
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
        consecutive_disconnects_ = 0;
        last_heartbeat_ms_ = esp_timer_get_time() / 1000;
        status_.active_broker_index = active_broker_index_;
        unlock();
    }

    ESP_LOGI(TAG, "MQTT connected as %s", client_id_.data());
    log_lan_access_info();

    esp_mqtt_client_subscribe(mqtt_client_, topic_cmd_barrier_.data(), 1);
    esp_mqtt_client_subscribe(mqtt_client_, topic_cmd_slots_.data(), 1);
    esp_mqtt_client_subscribe(mqtt_client_, topic_cmd_cards_.data(), 1);
    esp_mqtt_client_subscribe(mqtt_client_, topic_cmd_settings_.data(), 1);
    esp_mqtt_client_subscribe(mqtt_client_, topic_cmd_relay_.data(), 1);
    esp_mqtt_client_subscribe(mqtt_client_, topic_cmd_system_.data(), 1);
    esp_mqtt_client_subscribe(mqtt_client_, topic_cmd_auth_.data(), 1);
    esp_mqtt_client_subscribe(mqtt_client_, topic_cmd_reserve_.data(), 1);

    esp_mqtt_client_publish(mqtt_client_, topic_online_.data(), "online", 6, 1, 1);

    // Đẩy bù các sự kiện đã lưu tạm lúc server sập trước khi đồng bộ status/cards/parked
    flush_offline_events();
    publish_status();
    publish_env();
    publish_cards();
    publish_parked();
}

void MqttDashboard::handle_mqtt_disconnected() {
    bool trigger_failover = false;
    if (lock()) {
        mqtt_connected_ = false;
        if (consecutive_disconnects_ < 250) {
            ++consecutive_disconnects_;
        }
        trigger_failover = (consecutive_disconnects_ >= FAILOVER_DISCONNECT_THRESHOLD);
        unlock();
    }

    ESP_LOGW(TAG, "MQTT disconnected (running offline fail-safe mode)");
    if (trigger_failover) {
        maybe_failover_broker();
    }
}

void MqttDashboard::handle_mqtt_message(const char* topic,
                                        size_t topic_len,
                                        const char* data,
                                        size_t data_len) {
    char payload[640]{};
    const size_t copy_len = (data_len < sizeof(payload) - 1) ? data_len : (sizeof(payload) - 1);
    if (data != nullptr && copy_len > 0) {
        std::memcpy(payload, data, copy_len);
    }
    payload[copy_len] = '\0';

    auto topic_matches = [topic, topic_len](const char* expected) {
        return std::strlen(expected) == topic_len && std::memcmp(topic, expected, topic_len) == 0;
    };

    if (topic_matches(topic_cmd_auth_.data())) {
        handle_auth_command(payload);
        return;
    }

    // Lệnh đặt chỗ từ Driver WebApp xác thực bằng pin_hash của chính thẻ (hoặc Admin SHA-256)
    if (topic_matches(topic_cmd_reserve_.data())) {
        handle_reserve_command(payload);
        return;
    }

    // Chặn mọi lệnh gửi từ Server -> ESP32 nếu không có xác thực Admin SHA-256 hợp lệ
    if (!verify_command_auth(payload)) {
        ESP_LOGW(TAG, "UNAUTHORIZED MQTT command rejected on topic: %.*s",
                 static_cast<int>(topic_len), topic);
        char note[96]{};
        std::snprintf(note,
                      sizeof(note),
                      "Tu choi lenh khong hop le (%.*s)",
                      static_cast<int>(topic_len > 48 ? 48 : topic_len),
                      topic);
        publish_event("CMD_UNAUTHORIZED", "---", note);
        return;
    }

    if (topic_matches(topic_cmd_barrier_.data())) {
        char cmd_val[16]{};
        if (extract_json_string(payload, "cmd", cmd_val, sizeof(cmd_val))) {
            if (iequals(cmd_val, "OPEN")) {
                handle_barrier_command(true);
            } else if (iequals(cmd_val, "CLOSE")) {
                handle_barrier_command(false);
            }
        } else if (iequals(payload, "OPEN") || std::strstr(payload, "\"open\"") != nullptr ||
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
    } else if (topic_matches(topic_cmd_relay_.data())) {
        handle_relay_command(payload);
    } else if (topic_matches(topic_cmd_system_.data())) {
        handle_system_command(payload);
    }
}

void MqttDashboard::handle_auth_command(const char* json) {
    char action[16]{};
    char req_id[40]{};
    extract_json_string(json, "action", action, sizeof(action));
    extract_json_string(json, "req_id", req_id, sizeof(req_id));

    const bool authed = verify_command_auth(json);
    if (!authed) {
        ESP_LOGW(TAG, "Admin auth FAILED (action=%s)", action[0] ? action : "verify");
        publish_auth_result(req_id, action[0] ? action : "verify", false, "INVALID_CREDENTIALS");
        publish_event("AUTH_FAILED", "---", "Sai tai khoan hoac mat khau Admin");
        return;
    }

    if (iequals(action, "change")) {
        char new_u[80]{};
        char new_p[80]{};
        if (!extract_json_string(json, "new_user_hash", new_u, sizeof(new_u)) ||
            !extract_json_string(json, "new_pass_hash", new_p, sizeof(new_p)) ||
            update_admin_hashes(new_u, new_p) != ESP_OK) {
            publish_auth_result(req_id, "change", false, "INVALID_HASH_FORMAT");
            return;
        }
        ESP_LOGI(TAG, "Admin credentials updated (SHA-256 persisted to NVS)");
        publish_auth_result(req_id, "change", true);
        publish_event("AUTH_UPDATED", "---", "Cap nhat tai khoan/mat khau Admin (SHA-256)");
        return;
    }

    publish_auth_result(req_id, "verify", true);
    publish_event("AUTH_LOGIN", "---", "Admin dang nhap thanh cong");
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

    const bool has_total = extract_json_int(json, "total_slots", &total);
    const bool has_occupied = extract_json_int(json, "occupied_slots", &occupied);
    const bool has_delta = extract_json_int(json, "delta", &delta);

    if (total < 1) total = 1;
    if (total > 200) total = 200;

    if (!has_occupied && has_delta) {
        occupied += delta;
    }
    if (occupied < 0) occupied = 0;
    if (occupied > total) occupied = total;

    const bool changed =
        (static_cast<uint8_t>(total) != cur.total_slots) ||
        (static_cast<uint8_t>(occupied) != cur.occupied_slots);

    set_slots(static_cast<uint8_t>(occupied), static_cast<uint8_t>(total));

    if (changed && (has_total || has_occupied || has_delta)) {
        char note[64]{};
        std::snprintf(note, sizeof(note), "Cap nhat slot: %d/%d dang do", occupied, total);
        publish_event("SLOTS_UPDATED", "---", note);
    }
}

void MqttDashboard::handle_cards_command(const char* json) {
    char action[16]{};
    char uid_str[32]{};
    char label[32]{};

    if (!extract_json_string(json, "action", action, sizeof(action))) {
        return;
    }

    if (iequals(action, "clear")) {
        clear_cards();
        publish_cards();
        publish_event("CARDS_CLEARED", "---", "Xoa toan bo danh sach the Whitelist");
        return;
    }

    if (!extract_json_string(json, "uid", uid_str, sizeof(uid_str))) {
        return;
    }
    extract_json_string(json, "label", label, sizeof(label));

    std::array<uint8_t, 4> uid{};
    if (!parse_uid(uid_str, uid)) {
        return;
    }

    if (iequals(action, "add")) {
        char pin[16]{};
        const bool has_pin = extract_json_string(json, "pin", pin, sizeof(pin));
        if (add_card(uid, label, has_pin ? pin : "1234") == ESP_OK) {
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

    char mode_str[24]{};
    if (extract_json_string(json, "gate_mode", mode_str, sizeof(mode_str))) {
        GateOperatingMode mode = GateOperatingMode::AUTO;
        if (parse_gate_mode(mode_str, &mode)) {
            set_gate_mode(mode);
            char note[64]{};
            std::snprintf(note, sizeof(note), "Chuyen che do cong -> %s", gate_mode_to_str(mode));
            publish_event("MODE_CHANGED", "---", note);
        }
    }

    const ParkingStatus cur = get_status();
    int close_ms = static_cast<int>(cur.close_delay_ms);
    int timeout_ms = static_cast<int>(cur.no_pass_timeout_ms);
    const bool has_close = extract_json_int(json, "close_delay_ms", &close_ms);
    const bool has_timeout = extract_json_int(json, "no_pass_timeout_ms", &timeout_ms);

    if (has_close || has_timeout) {
        const uint32_t safe_close = clamp_u32(
            (close_ms > 0) ? static_cast<uint32_t>(close_ms) : MIN_CLOSE_DELAY_MS,
            MIN_CLOSE_DELAY_MS,
            MAX_CLOSE_DELAY_MS);
        const uint32_t safe_timeout = clamp_u32(
            (timeout_ms > 0) ? static_cast<uint32_t>(timeout_ms) : MIN_NO_PASS_TIMEOUT_MS,
            MIN_NO_PASS_TIMEOUT_MS,
            MAX_NO_PASS_TIMEOUT_MS);
        set_timings(safe_close, safe_timeout);
        char note[72]{};
        std::snprintf(note,
                      sizeof(note),
                      "Cap nhat timer: close=%ums, timeout=%ums",
                      static_cast<unsigned>(safe_close),
                      static_cast<unsigned>(safe_timeout));
        publish_event("SETTINGS", "---", note);
    }
}

void MqttDashboard::handle_relay_command(const char* json) {
    RelayCommand cmd{};

    char action_str[24]{};
    if (extract_json_string(json, "action", action_str, sizeof(action_str)) &&
        iequals(action_str, "test_alarm")) {
        cmd.channel = 2;
        cmd.action = RelayCommandAction::TEST_ALARM;
        if (lock()) {
            pending_relay_cmd_ = cmd;
            has_pending_relay_cmd_ = true;
            unlock();
        }
        return;
    }

    int ch = 1;
    extract_json_int(json, "channel", &ch);
    cmd.channel = (ch == 2) ? 2 : 1;

    int pulse_ms = 0;
    if (extract_json_int(json, "pulse_ms", &pulse_ms) && pulse_ms > 0) {
        cmd.action = RelayCommandAction::PULSE;
        cmd.pulse_ms = clamp_u32(static_cast<uint32_t>(pulse_ms), 50, 5000);
    } else {
        char state_str[16]{};
        if (!extract_json_string(json, "state", state_str, sizeof(state_str))) {
            return;
        }
        if (iequals(state_str, "on") || iequals(state_str, "1")) {
            cmd.action = RelayCommandAction::ON;
        } else if (iequals(state_str, "off") || iequals(state_str, "0")) {
            cmd.action = RelayCommandAction::OFF;
        } else if (iequals(state_str, "toggle")) {
            cmd.action = RelayCommandAction::TOGGLE;
        } else {
            return;
        }
    }

    if (lock()) {
        pending_relay_cmd_ = cmd;
        has_pending_relay_cmd_ = true;
        unlock();
    }
}

void MqttDashboard::handle_system_command(const char* json) {
    char action_str[24]{};
    if (!extract_json_string(json, "action", action_str, sizeof(action_str))) {
        return;
    }

    SystemCommandAction sys_act = SystemCommandAction::NONE;
    if (iequals(action_str, "sync")) {
        flush_offline_events();
        publish_status();
        publish_cards();
        sys_act = SystemCommandAction::SYNC;
    } else if (iequals(action_str, "reset_parked")) {
        const ParkingStatus cur = get_status();
        set_slots(0, cur.total_slots);
        sys_act = SystemCommandAction::RESET_PARKED;
    } else if (iequals(action_str, "clear_cards")) {
        clear_cards();
        publish_cards();
        publish_event("CARDS_CLEARED", "---", "Xoa toan bo danh sach the Whitelist");
        sys_act = SystemCommandAction::CLEAR_CARDS;
    } else if (iequals(action_str, "reboot") || iequals(action_str, "restart")) {
        sys_act = SystemCommandAction::REBOOT;
    }

    if (sys_act != SystemCommandAction::NONE && lock()) {
        pending_sys_cmd_ = sys_act;
        has_pending_sys_cmd_ = true;
        unlock();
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
        publish_env();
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
        publish_env();
        publish_status();
    }
}

void MqttDashboard::set_relay_state(bool relay1_on, bool relay2_on) {
    bool changed = false;
    if (!lock()) return;
    if (status_.relay1_on != relay1_on || status_.relay2_on != relay2_on) {
        status_.relay1_on = relay1_on;
        status_.relay2_on = relay2_on;
        changed = true;
    }
    unlock();

    if (changed) {
        publish_env();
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
        publish_env();
        publish_status();
    }
}

void MqttDashboard::set_slots(uint8_t occupied, uint8_t total) {
    const uint8_t safe_total = (total == 0) ? 1 : ((total > 200) ? 200 : total);
    const uint8_t target_occ = (occupied > safe_total) ? safe_total : occupied;

    std::array<std::array<uint8_t, 4>, MAX_PARKED> removed_uids{};
    size_t removed_n = 0;
    bool changed = false;
    bool total_changed = false;
    if (!lock()) return;
    if (status_.total_slots != safe_total) {
        status_.total_slots = safe_total;
        total_changed = true;
        changed = true;
    }

    // Số slot không trống luôn bằng đúng số thẻ đang có trong danh sách parked_
    // Nếu yêu cầu giảm số xe đang đỗ (hoặc Reset 0 / giảm total_slots) -> xóa bớt các thẻ vào sớm nhất
    while (count_parked_unlocked() > target_occ) {
        int oldest_idx = -1;
        for (size_t i = 0; i < parked_.size(); ++i) {
            if (!parked_[i].active) continue;
            if (oldest_idx < 0 || parked_[i].entry_uptime_s < parked_[oldest_idx].entry_uptime_s) {
                oldest_idx = static_cast<int>(i);
            }
        }
        if (oldest_idx < 0) break;
        if (removed_n < removed_uids.size()) {
            removed_uids[removed_n++] = parked_[oldest_idx].uid;
        }
        parked_[oldest_idx].active = false;
        parked_[oldest_idx].uid.fill(0);
        parked_[oldest_idx].entry_uptime_s = 0;
        changed = true;
    }

    const uint8_t exact_occ = count_parked_unlocked();
    if (status_.occupied_slots != exact_occ) {
        status_.occupied_slots = exact_occ;
        changed = true;
    }
    unlock();

    if (total_changed) {
        save_config_to_nvs();
    }
    for (size_t i = 0; i < removed_n; ++i) {
        publish_user_vehicle(removed_uids[i], false, 0);
    }
    if (removed_n > 0) {
        publish_parked();
    }
    if (changed) {
        publish_status();
    }
}

void MqttDashboard::increment_occupied() {
    // Số slot đang sử dụng phải khớp 100% số thẻ trong danh sách parked_ -> không tăng ảo khi không có thẻ
    bool changed = false;
    if (!lock()) return;
    const uint8_t exact_occ = count_parked_unlocked();
    if (status_.occupied_slots != exact_occ) {
        status_.occupied_slots = exact_occ;
        changed = true;
    }
    unlock();
    if (changed) {
        publish_status();
    }
}

void MqttDashboard::decrement_occupied() {
    // Trả 1 chỗ trống = xóa 1 thẻ vào sớm nhất khỏi danh sách đang đỗ để occupied_slots == parked_count()
    std::array<uint8_t, 4> removed_uid{};
    bool removed = false;
    bool changed = false;
    if (!lock()) return;
    int oldest_idx = -1;
    for (size_t i = 0; i < parked_.size(); ++i) {
        if (!parked_[i].active) continue;
        if (oldest_idx < 0 || parked_[i].entry_uptime_s < parked_[oldest_idx].entry_uptime_s) {
            oldest_idx = static_cast<int>(i);
        }
    }
    if (oldest_idx >= 0) {
        removed_uid = parked_[oldest_idx].uid;
        parked_[oldest_idx].active = false;
        parked_[oldest_idx].uid.fill(0);
        parked_[oldest_idx].entry_uptime_s = 0;
        removed = true;
        changed = true;
    }
    const uint8_t exact_occ = count_parked_unlocked();
    if (status_.occupied_slots != exact_occ) {
        status_.occupied_slots = exact_occ;
        changed = true;
    }
    unlock();

    if (removed) {
        publish_user_vehicle(removed_uid, false, 0);
        publish_parked();
    }
    if (changed) {
        publish_status();
    }
}

void MqttDashboard::set_last_latency_ms(uint32_t latency_ms) {
    if (!lock()) return;
    status_.last_latency_ms = latency_ms;
    unlock();
    publish_status();
}

void MqttDashboard::record_scan_result(bool ok) {
    if (!lock()) return;
    if (ok) {
        ++status_.scan_ok;
    } else {
        ++status_.scan_err;
    }
    unlock();
}

void MqttDashboard::set_environment(float temp_c, float hum_pct, bool fire_alert, bool valid) {
    bool changed = false;
    if (!lock()) return;
    const bool temp_diff = std::fabs(status_.temperature_c - temp_c) >= 0.1f;
    const bool hum_diff = std::fabs(status_.humidity_pct - hum_pct) >= 0.5f;
    if (status_.dht_valid != valid || status_.fire_alert != fire_alert || temp_diff || hum_diff) {
        status_.temperature_c = temp_c;
        status_.humidity_pct = hum_pct;
        status_.fire_alert = fire_alert;
        status_.dht_valid = valid;
        changed = true;
    }
    unlock();

    if (changed) {
        publish_env();
        publish_status();
    }
}

uint8_t MqttDashboard::count_parked_unlocked() const {
    uint8_t count = 0;
    for (const auto& p : parked_) {
        if (p.active) ++count;
    }
    return count;
}

uint8_t MqttDashboard::count_reservations_unlocked() const {
    uint8_t count = 0;
    for (const auto& r : reservations_) {
        if (r.active) ++count;
    }
    return count;
}

bool MqttDashboard::verify_driver_pin_hash(const std::array<uint8_t, 4>& uid,
                                           const char* pin_hash) const {
    if (pin_hash == nullptr || pin_hash[0] == '\0') return false;
    if (!lock()) return false;
    bool matched = false;
    bool registered = false;
    for (const auto& card : cards_) {
        if (card.active && card.uid == uid) {
            registered = true;
            matched = (card.pin_hash[0] != '\0' && std::strcmp(card.pin_hash.data(), pin_hash) == 0);
            break;
        }
    }
    const bool wl = status_.require_whitelist;
    unlock();

    if (registered) return matched;
    if (!wl) {
        char default_h[17]{};
        compute_pin_hash(uid, "1234", default_h);
        return std::strcmp(default_h, pin_hash) == 0;
    }
    return false;
}

void MqttDashboard::handle_reserve_command(const char* json) {
    char action[16]{};
    char uid_str[32]{};
    if (!extract_json_string(json, "action", action, sizeof(action)) ||
        !extract_json_string(json, "uid", uid_str, sizeof(uid_str))) {
        return;
    }
    std::array<uint8_t, 4> uid{};
    if (!parse_uid(uid_str, uid)) {
        return;
    }

    if (iequals(action, "reserve")) {
        int ttl_s = static_cast<int>(DEFAULT_RESERVE_TTL_S);
        extract_json_int(json, "ttl_s", &ttl_s);
        if (ttl_s < 60) ttl_s = 60;
        if (ttl_s > 3600) ttl_s = 3600;
        if (reserve_slot(uid, ttl_s) == ESP_OK) {
            publish_event("SLOT_RESERVED", uid, "Dat truoc 1 cho do qua Driver WebApp");
        }
    } else if (iequals(action, "cancel")) {
        if (cancel_reservation(uid) == ESP_OK) {
            publish_event("RESERVE_CANCELED", uid, "Huy dat cho truoc");
        }
    }
}

bool MqttDashboard::is_card_parked(const std::array<uint8_t, 4>& uid) const {
    if (!lock()) return false;
    bool found = false;
    for (const auto& p : parked_) {
        if (p.active && p.uid == uid) {
            found = true;
            break;
        }
    }
    unlock();
    return found;
}

bool MqttDashboard::mark_card_entered(const std::array<uint8_t, 4>& uid) {
    if (!lock()) return false;
    for (const auto& p : parked_) {
        if (p.active && p.uid == uid) {
            unlock();
            return false;
        }
    }
    for (auto& r : reservations_) {
        if (r.active && r.uid == uid) {
            r.active = false;
            r.uid.fill(0);
            r.expire_uptime_s = 0;
        }
    }
    status_.reserved_slots = count_reservations_unlocked();

    int64_t entered_at_s = 0;
    bool stored = false;
    if (count_parked_unlocked() < status_.total_slots) {
        for (auto& p : parked_) {
            if (!p.active) {
                p.uid = uid;
                p.entry_uptime_s = esp_timer_get_time() / 1000000LL;
                entered_at_s = p.entry_uptime_s;
                p.active = true;
                stored = true;
                break;
            }
        }
    }
    status_.occupied_slots = count_parked_unlocked();
    unlock();

    if (stored) {
        publish_user_vehicle(uid, true, entered_at_s);
        publish_parked();
        publish_status();
    }
    return stored;
}

bool MqttDashboard::mark_card_exited(const std::array<uint8_t, 4>& uid) {
    if (!lock()) return false;
    bool removed = false;
    for (auto& p : parked_) {
        if (p.active && p.uid == uid) {
            p.active = false;
            p.uid.fill(0);
            p.entry_uptime_s = 0;
            removed = true;
            break;
        }
    }
    status_.occupied_slots = count_parked_unlocked();
    unlock();

    if (removed) {
        publish_user_vehicle(uid, false, 0);
        publish_parked();
        publish_status();
    }
    return removed;
}

void MqttDashboard::clear_parked_cards() {
    std::array<std::array<uint8_t, 4>, MAX_PARKED> cleared{};
    size_t cleared_n = 0;
    if (!lock()) return;
    for (auto& p : parked_) {
        if (p.active && cleared_n < cleared.size()) {
            cleared[cleared_n++] = p.uid;
        }
        p.active = false;
        p.uid.fill(0);
        p.entry_uptime_s = 0;
    }
    status_.occupied_slots = 0;
    unlock();
    for (size_t i = 0; i < cleared_n; ++i) {
        publish_user_vehicle(cleared[i], false, 0);
    }
    publish_parked();
    publish_status();
}

size_t MqttDashboard::parked_count() const {
    if (!lock()) return 0;
    size_t count = 0;
    for (const auto& p : parked_) {
        if (p.active) ++count;
    }
    unlock();
    return count;
}

esp_err_t MqttDashboard::reserve_slot(const std::array<uint8_t, 4>& uid, int64_t duration_s) {
    if (!lock()) return ESP_ERR_TIMEOUT;
    for (const auto& p : parked_) {
        if (p.active && p.uid == uid) {
            unlock();
            return ESP_ERR_INVALID_STATE;
        }
    }
    const int64_t now_s = esp_timer_get_time() / 1000000LL;
    for (auto& r : reservations_) {
        if (r.active && r.uid == uid) {
            r.expire_uptime_s = now_s + duration_s;
            unlock();
            publish_parked();
            publish_status();
            return ESP_OK;
        }
    }
    const uint8_t used = status_.occupied_slots + count_reservations_unlocked();
    if (used >= status_.total_slots) {
        unlock();
        return ESP_ERR_NO_MEM;
    }
    for (auto& r : reservations_) {
        if (!r.active) {
            r.uid = uid;
            r.expire_uptime_s = now_s + duration_s;
            r.active = true;
            status_.reserved_slots = count_reservations_unlocked();
            unlock();
            publish_parked();
            publish_status();
            return ESP_OK;
        }
    }
    unlock();
    return ESP_ERR_NO_MEM;
}

esp_err_t MqttDashboard::cancel_reservation(const std::array<uint8_t, 4>& uid) {
    if (!lock()) return ESP_ERR_TIMEOUT;
    bool found = false;
    for (auto& r : reservations_) {
        if (r.active && r.uid == uid) {
            r.active = false;
            r.uid.fill(0);
            r.expire_uptime_s = 0;
            found = true;
            break;
        }
    }
    if (found) {
        status_.reserved_slots = count_reservations_unlocked();
    }
    unlock();
    if (found) {
        publish_parked();
        publish_status();
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

bool MqttDashboard::has_reservation(const std::array<uint8_t, 4>& uid) const {
    if (!lock()) return false;
    bool found = false;
    for (const auto& r : reservations_) {
        if (r.active && r.uid == uid) {
            found = true;
            break;
        }
    }
    unlock();
    return found;
}

void MqttDashboard::expire_stale_reservations() {
    const int64_t now_s = esp_timer_get_time() / 1000000LL;
    bool changed = false;
    if (!lock()) return;
    for (auto& r : reservations_) {
        if (r.active && now_s >= r.expire_uptime_s) {
            r.active = false;
            r.uid.fill(0);
            r.expire_uptime_s = 0;
            changed = true;
        }
    }
    if (changed) {
        status_.reserved_slots = count_reservations_unlocked();
    }
    unlock();
    if (changed) {
        publish_parked();
        publish_status();
    }
}

void MqttDashboard::set_gate_mode(GateOperatingMode mode) {
    bool changed = false;
    if (!lock()) return;
    if (status_.gate_mode != mode) {
        status_.gate_mode = mode;
        changed = true;
    }
    unlock();

    if (changed) {
        save_config_to_nvs();
        publish_status();
    }
}

void MqttDashboard::set_timings(uint32_t close_delay_ms, uint32_t no_pass_timeout_ms) {
    const uint32_t safe_close = clamp_u32(close_delay_ms, MIN_CLOSE_DELAY_MS, MAX_CLOSE_DELAY_MS);
    const uint32_t safe_timeout =
        clamp_u32(no_pass_timeout_ms, MIN_NO_PASS_TIMEOUT_MS, MAX_NO_PASS_TIMEOUT_MS);

    bool changed = false;
    if (!lock()) return;
    if (status_.close_delay_ms != safe_close || status_.no_pass_timeout_ms != safe_timeout) {
        status_.close_delay_ms = safe_close;
        status_.no_pass_timeout_ms = safe_timeout;
        changed = true;
    }
    unlock();

    if (changed) {
        save_config_to_nvs();
        publish_status();
    }
}

ParkingStatus MqttDashboard::get_status() const {
    ParkingStatus copy{};
    if (!lock()) return copy;
    copy = status_;
    copy.reserved_slots = count_reservations_unlocked();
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

    const uint8_t used = st.occupied_slots + st.reserved_slots;
    const uint8_t free_slots = (st.total_slots >= used) ? (st.total_slots - used) : 0;
    const long long uptime_s = static_cast<long long>(esp_timer_get_time() / 1000000LL);
    const uint32_t total_scans = st.scan_ok + st.scan_err;
    const float err_pct = (total_scans > 0)
                              ? (100.0f * static_cast<float>(st.scan_err) / static_cast<float>(total_scans))
                              : 0.0f;

    char payload[768]{};
    const int len = std::snprintf(
        payload,
        sizeof(payload),
        "{\"barrier_open\":%s,\"gate_state\":\"%s\",\"gate_mode\":\"%s\","
        "\"ir_before\":%s,\"ir_after\":%s,\"relay1_on\":%s,\"relay2_on\":%s,"
        "\"total_slots\":%u,\"occupied_slots\":%u,\"reserved_slots\":%u,\"free_slots\":%u,"
        "\"require_whitelist\":%s,\"auth_required\":%s,\"close_delay_ms\":%u,\"no_pass_timeout_ms\":%u,"
        "\"broker_index\":%u,\"offline_queue\":%u,\"last_uid\":\"%s\",\"uptime_s\":%lld,"
        "\"last_latency_ms\":%" PRIu32 ",\"scan_ok\":%" PRIu32 ",\"scan_err\":%" PRIu32
        ",\"scan_err_pct\":%.2f,\"dht_valid\":%s,\"temp_c\":%.1f,\"hum_pct\":%.1f,"
        "\"fire_alert\":%s,\"tls\":%s,\"hmac\":%s}",
        st.barrier_open ? "true" : "false",
        gate_esc,
        gate_mode_to_str(st.gate_mode),
        st.ir_before ? "true" : "false",
        st.ir_after ? "true" : "false",
        st.relay1_on ? "true" : "false",
        st.relay2_on ? "true" : "false",
        static_cast<unsigned>(st.total_slots),
        static_cast<unsigned>(st.occupied_slots),
        static_cast<unsigned>(st.reserved_slots),
        static_cast<unsigned>(free_slots),
        st.require_whitelist ? "true" : "false",
        st.auth_required ? "true" : "false",
        static_cast<unsigned>(st.close_delay_ms),
        static_cast<unsigned>(st.no_pass_timeout_ms),
        static_cast<unsigned>(st.active_broker_index),
        static_cast<unsigned>(st.offline_queue_count),
        uid_esc,
        uptime_s,
        st.last_latency_ms,
        st.scan_ok,
        st.scan_err,
        static_cast<double>(err_pct),
        st.dht_valid ? "true" : "false",
        static_cast<double>(st.temperature_c),
        static_cast<double>(st.humidity_pct),
        st.fire_alert ? "true" : "false",
        st.tls_enabled ? "true" : "false",
        st.hmac_enabled ? "true" : "false");

    const int msg_id = esp_mqtt_client_publish(mqtt_client_,
                                               topic_status_.data(),
                                               payload,
                                               len,
                                               0,
                                               1);
    publish_guard_status();
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t MqttDashboard::publish_env() {
    if (!is_mqtt_connected() || mqtt_client_ == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    ParkingStatus st = get_status();
    const long long uptime_s = static_cast<long long>(esp_timer_get_time() / 1000000LL);
    char payload[160]{};
    const int len = std::snprintf(
        payload,
        sizeof(payload),
        "{\"dht_valid\":%s,\"temp_c\":%.1f,\"hum_pct\":%.1f,\"fire_alert\":%s,\"uptime_s\":%lld}",
        st.dht_valid ? "true" : "false",
        static_cast<double>(st.temperature_c),
        static_cast<double>(st.humidity_pct),
        st.fire_alert ? "true" : "false",
        uptime_s);
    const int msg_id = esp_mqtt_client_publish(mqtt_client_,
                                               topic_env_.data(),
                                               payload,
                                               len,
                                               0,
                                               1);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t MqttDashboard::publish_guard_status() {
    if (!is_mqtt_connected() || mqtt_client_ == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    ParkingStatus st = get_status();
    const uint8_t used = static_cast<uint8_t>(st.occupied_slots + st.reserved_slots);
    const uint8_t free_slots = (st.total_slots >= used) ? (st.total_slots - used) : 0;
    const long long uptime_s = static_cast<long long>(esp_timer_get_time() / 1000000LL);
    char payload[280]{};
    const int len = std::snprintf(
        payload,
        sizeof(payload),
        "{\"barrier_open\":%s,\"ir_before\":%s,\"ir_after\":%s,"
        "\"total_slots\":%u,\"occupied_slots\":%u,\"free_slots\":%u,"
        "\"dht_valid\":%s,\"temp_c\":%.1f,\"hum_pct\":%.1f,\"fire_alert\":%s,\"uptime_s\":%lld}",
        st.barrier_open ? "true" : "false",
        st.ir_before ? "true" : "false",
        st.ir_after ? "true" : "false",
        static_cast<unsigned>(st.total_slots),
        static_cast<unsigned>(st.occupied_slots),
        static_cast<unsigned>(free_slots),
        st.dht_valid ? "true" : "false",
        static_cast<double>(st.temperature_c),
        static_cast<double>(st.humidity_pct),
        st.fire_alert ? "true" : "false",
        uptime_s);
    const int msg_id = esp_mqtt_client_publish(mqtt_client_,
                                               topic_guard_status_.data(),
                                               payload,
                                               len,
                                               0,
                                               1);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t MqttDashboard::publish_user_vehicle(const std::array<uint8_t, 4>& uid,
                                              bool parked,
                                              int64_t entry_uptime_s) {
    if (!is_mqtt_connected() || mqtt_client_ == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    char uid_hex[12]{};
    std::snprintf(uid_hex, sizeof(uid_hex), "%02X%02X%02X%02X", uid[0], uid[1], uid[2], uid[3]);
    char uid_colon[20]{};
    format_uid(uid, uid_colon, sizeof(uid_colon));
    char topic[96]{};
    std::snprintf(topic, sizeof(topic), "%s/user/%s", topic_prefix_.data(), uid_hex);
    const long long uptime_s = static_cast<long long>(esp_timer_get_time() / 1000000LL);
    char payload[160]{};
    const int len = std::snprintf(
        payload,
        sizeof(payload),
        "{\"uid\":\"%s\",\"parked\":%s,\"entry_uptime_s\":%lld,\"uptime_s\":%lld}",
        uid_colon,
        parked ? "true" : "false",
        static_cast<long long>(entry_uptime_s),
        uptime_s);
    const int msg_id = esp_mqtt_client_publish(mqtt_client_, topic, payload, len, 1, 1);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t MqttDashboard::publish_guard_parked() {
    if (!is_mqtt_connected() || mqtt_client_ == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    std::string json;
    json.reserve(512);
    json += "{\"parked\":[";
    if (lock()) {
        bool first = true;
        for (const auto& p : parked_) {
            if (!p.active) continue;
            char uid_buf[20]{};
            format_uid(p.uid, uid_buf, sizeof(uid_buf));
            char label_esc[64]{};
            const char* lbl = "Khach vang lai";
            for (const auto& c : cards_) {
                if (c.active && c.uid == p.uid && c.label[0] != '\0') {
                    lbl = c.label.data();
                    break;
                }
            }
            escape_json_string(lbl, label_esc, sizeof(label_esc));
            char item[160]{};
            std::snprintf(item,
                          sizeof(item),
                          "%s{\"uid\":\"%s\",\"label\":\"%s\",\"entry_uptime_s\":%lld}",
                          first ? "" : ",",
                          uid_buf,
                          label_esc,
                          static_cast<long long>(p.entry_uptime_s));
            json += item;
            first = false;
        }
        unlock();
    }
    json += "]}";
    const int msg_id = esp_mqtt_client_publish(mqtt_client_,
                                               topic_guard_parked_.data(),
                                               json.c_str(),
                                               static_cast<int>(json.size()),
                                               1,
                                               1);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t MqttDashboard::publish_event(const char* event, const char* uid, const char* note) {
    const int64_t uptime_s = esp_timer_get_time() / 1000000LL;

    if (!is_mqtt_connected() || mqtt_client_ == nullptr) {
        queue_offline_event(event, uid, note, uptime_s);
        return ESP_ERR_INVALID_STATE;
    }

    char evt_esc[48]{};
    char uid_esc[40]{};
    char note_esc[96]{};
    escape_json_string((event != nullptr) ? event : "INFO", evt_esc, sizeof(evt_esc));
    escape_json_string((uid != nullptr && uid[0] != '\0') ? uid : "---", uid_esc, sizeof(uid_esc));
    escape_json_string((note != nullptr) ? note : "", note_esc, sizeof(note_esc));

    char tag[17]{};
    compute_event_tag(cfg_.hmac_secret, uptime_s, evt_esc, uid_esc, tag);

    char payload[320]{};
    const int len = std::snprintf(
        payload,
        sizeof(payload),
        "{\"uptime_s\":%lld,\"event\":\"%s\",\"uid\":\"%s\",\"note\":\"%s\",\"hmac\":\"%s\"}",
        static_cast<long long>(uptime_s),
        evt_esc,
        uid_esc,
        note_esc,
        tag);

    const int msg_id = esp_mqtt_client_publish(mqtt_client_,
                                               topic_event_.data(),
                                               payload,
                                               len,
                                               1,
                                               0);
    if (msg_id < 0) {
        queue_offline_event(event, uid, note, uptime_s);
        return ESP_FAIL;
    }
    return ESP_OK;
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

            char item[180]{};
            std::snprintf(item,
                          sizeof(item),
                          "%s{\"uid\":\"%s\",\"label\":\"%s\",\"pin_hash\":\"%s\"}",
                          first ? "" : ",",
                          uid_buf,
                          label_esc,
                          card.pin_hash.data());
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

esp_err_t MqttDashboard::publish_parked() {
    if (!is_mqtt_connected() || mqtt_client_ == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }

    std::string json;
    json.reserve(512);
    json += "{\"parked\":[";

    if (lock()) {
        bool first = true;
        for (const auto& p : parked_) {
            if (!p.active) continue;
            char uid_buf[20]{};
            format_uid(p.uid, uid_buf, sizeof(uid_buf));
            char item[96]{};
            std::snprintf(item,
                          sizeof(item),
                          "%s{\"uid\":\"%s\",\"entry_uptime_s\":%lld}",
                          first ? "" : ",",
                          uid_buf,
                          static_cast<long long>(p.entry_uptime_s));
            json += item;
            first = false;
        }

        json += "],\"reservations\":[";
        first = true;
        for (const auto& r : reservations_) {
            if (!r.active) continue;
            char uid_buf[20]{};
            format_uid(r.uid, uid_buf, sizeof(uid_buf));
            char item[96]{};
            std::snprintf(item,
                          sizeof(item),
                          "%s{\"uid\":\"%s\",\"expire_uptime_s\":%lld}",
                          first ? "" : ",",
                          uid_buf,
                          static_cast<long long>(r.expire_uptime_s));
            json += item;
            first = false;
        }
        unlock();
    }

    json += "]}";
    const int msg_id = esp_mqtt_client_publish(mqtt_client_,
                                               topic_parked_.data(),
                                               json.c_str(),
                                               static_cast<int>(json.size()),
                                               1,
                                               1);
    publish_guard_parked();
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t MqttDashboard::add_card(const std::array<uint8_t, 4>& uid,
                                  const char* label,
                                  const char* pin) {
    if (!lock()) return ESP_ERR_TIMEOUT;

    char pin_h[17]{};
    compute_pin_hash(uid, pin, pin_h);

    for (auto& card : cards_) {
        if (card.active && card.uid == uid) {
            copy_str(card.label.data(), card.label.size(), (label != nullptr) ? label : "");
            copy_str(card.pin_hash.data(), card.pin_hash.size(), pin_h);
            unlock();
            save_cards_to_nvs();
            return ESP_OK;
        }
    }

    for (auto& card : cards_) {
        if (!card.active) {
            card.uid = uid;
            copy_str(card.label.data(), card.label.size(), (label != nullptr) ? label : "");
            copy_str(card.pin_hash.data(), card.pin_hash.size(), pin_h);
            card.active = true;
            unlock();
            save_cards_to_nvs();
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
            save_cards_to_nvs();
            return ESP_OK;
        }
    }

    unlock();
    return ESP_ERR_NOT_FOUND;
}

void MqttDashboard::clear_cards() {
    if (!lock()) return;
    for (auto& card : cards_) {
        card.active = false;
        card.uid.fill(0);
        card.label[0] = '\0';
    }
    unlock();
    save_cards_to_nvs();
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
        save_config_to_nvs();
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

bool MqttDashboard::take_pending_relay_command(RelayCommand* out_cmd) {
    if (out_cmd == nullptr || !lock()) {
        return false;
    }
    const bool has_cmd = has_pending_relay_cmd_;
    if (has_cmd) {
        *out_cmd = pending_relay_cmd_;
        has_pending_relay_cmd_ = false;
    }
    unlock();
    return has_cmd;
}

bool MqttDashboard::take_pending_system_command(SystemCommandAction* out_action) {
    if (out_action == nullptr || !lock()) {
        return false;
    }
    const bool has_cmd = has_pending_sys_cmd_;
    if (has_cmd) {
        *out_action = pending_sys_cmd_;
        pending_sys_cmd_ = SystemCommandAction::NONE;
        has_pending_sys_cmd_ = false;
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
