#include <array>

#include "mqtt_dashboard.hpp"
#include "unity.h"

TEST_CASE("MqttDashboard UID format/parse and topic builder", "[mqtt_dashboard][unit]") {
    const std::array<uint8_t, 4> expected{0xDE, 0xAD, 0xBE, 0xEF};
    char buf[64]{};

    MqttDashboard::format_uid(expected, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("DE:AD:BE:EF", buf);

    std::array<uint8_t, 4> parsed{};
    TEST_ASSERT_TRUE(MqttDashboard::parse_uid("de:ad:be:ef", parsed));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(), parsed.data(), 4);

    TEST_ASSERT_TRUE(MqttDashboard::parse_uid("DE-AD-BE-EF", parsed));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(), parsed.data(), 4);

    TEST_ASSERT_TRUE(MqttDashboard::parse_uid("DEADBEEF", parsed));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(), parsed.data(), 4);

    TEST_ASSERT_FALSE(MqttDashboard::parse_uid("DE:AD:BE", parsed));
    TEST_ASSERT_FALSE(MqttDashboard::parse_uid("GG:11:22:33", parsed));

    MqttDashboard::build_topic("smart_parking/gate1/", "/status", buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("smart_parking/gate1/status", buf);
}

TEST_CASE("MqttDashboard whitelist and slot counters", "[mqtt_dashboard][unit]") {
    MqttDashboardConfig cfg{};
    cfg.manage_wifi = false;
    cfg.total_slots = 3;
    cfg.require_whitelist = true;
    cfg.enable_nvs_persistence = false;

    MqttDashboard dash(cfg);

    const std::array<uint8_t, 4> uid1{0x11, 0x22, 0x33, 0x44};
    const std::array<uint8_t, 4> uid2{0xAA, 0xBB, 0xCC, 0xDD};

    TEST_ASSERT_FALSE(dash.is_card_authorized(uid1));
    TEST_ASSERT_EQUAL(ESP_OK, dash.add_card(uid1, "Xe A"));
    TEST_ASSERT_EQUAL_UINT32(1, dash.card_count());
    TEST_ASSERT_TRUE(dash.is_card_authorized(uid1));
    TEST_ASSERT_FALSE(dash.is_card_authorized(uid2));

    TEST_ASSERT_EQUAL(ESP_OK, dash.remove_card(uid1));
    TEST_ASSERT_EQUAL_UINT32(0, dash.card_count());
    TEST_ASSERT_FALSE(dash.is_card_authorized(uid1));

    TEST_ASSERT_EQUAL(ESP_OK, dash.add_card(uid1, "Xe A"));
    TEST_ASSERT_EQUAL(ESP_OK, dash.add_card(uid2, "Xe B"));
    dash.clear_cards();
    TEST_ASSERT_EQUAL_UINT32(0, dash.card_count());

    dash.set_whitelist_required(false);
    TEST_ASSERT_TRUE(dash.is_card_authorized(uid2));

    dash.increment_occupied();
    dash.increment_occupied();
    dash.increment_occupied();
    dash.increment_occupied();
    TEST_ASSERT_EQUAL_UINT8(3, dash.get_status().occupied_slots);

    // Reducing total capacity clamps occupied_slots cleanly
    dash.set_slots(3, 2);
    TEST_ASSERT_EQUAL_UINT8(2, dash.get_status().total_slots);
    TEST_ASSERT_EQUAL_UINT8(2, dash.get_status().occupied_slots);

    dash.decrement_occupied();
    TEST_ASSERT_EQUAL_UINT8(1, dash.get_status().occupied_slots);
}

TEST_CASE("MqttDashboard gate mode, dynamic timers, and offline event buffer", "[mqtt_dashboard][unit]") {
    MqttDashboardConfig cfg{};
    cfg.manage_wifi = false;
    cfg.total_slots = 6;
    cfg.enable_nvs_persistence = false;

    MqttDashboard dash(cfg);

    GateOperatingMode mode = GateOperatingMode::AUTO;
    TEST_ASSERT_TRUE(MqttDashboard::parse_gate_mode("HOLD_OPEN", &mode));
    TEST_ASSERT_EQUAL(static_cast<int>(GateOperatingMode::HOLD_OPEN), static_cast<int>(mode));
    TEST_ASSERT_EQUAL_STRING("HOLD_OPEN", MqttDashboard::gate_mode_to_str(mode));

    TEST_ASSERT_TRUE(MqttDashboard::parse_gate_mode("locked", &mode));
    TEST_ASSERT_EQUAL(static_cast<int>(GateOperatingMode::LOCKED), static_cast<int>(mode));
    TEST_ASSERT_FALSE(MqttDashboard::parse_gate_mode("UNKNOWN", &mode));

    dash.set_gate_mode(GateOperatingMode::LOCKED);
    TEST_ASSERT_EQUAL(static_cast<int>(GateOperatingMode::LOCKED),
                      static_cast<int>(dash.get_status().gate_mode));

    // Timer clamping
    dash.set_timings(50, 999999);
    TEST_ASSERT_EQUAL_UINT32(MqttDashboard::MIN_CLOSE_DELAY_MS, dash.get_status().close_delay_ms);
    TEST_ASSERT_EQUAL_UINT32(MqttDashboard::MAX_NO_PASS_TIMEOUT_MS,
                             dash.get_status().no_pass_timeout_ms);

    dash.set_timings(2500, 12000);
    TEST_ASSERT_EQUAL_UINT32(2500, dash.get_status().close_delay_ms);
    TEST_ASSERT_EQUAL_UINT32(12000, dash.get_status().no_pass_timeout_ms);

    // Offline event ring buffer captures events when server is down and caps at MAX_OFFLINE_EVENTS
    for (size_t i = 0; i < MqttDashboard::MAX_OFFLINE_EVENTS + 5; ++i) {
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                          dash.publish_event("CAR_ENTERED", "11:22:33:44", "Offline test"));
    }
    TEST_ASSERT_EQUAL_UINT32(MqttDashboard::MAX_OFFLINE_EVENTS, dash.offline_event_count());
    TEST_ASSERT_EQUAL_UINT8(MqttDashboard::MAX_OFFLINE_EVENTS,
                            dash.get_status().offline_queue_count);
}

TEST_CASE("MqttDashboard SHA-256 default admin auth and credential update", "[mqtt_dashboard][unit]") {
    char hash[65]{};
    MqttDashboard::sha256_hex("admin", hash);
    TEST_ASSERT_EQUAL_STRING("8c6976e5b5410415bde908bd4dee15dfb167a9c873fc4bb8a81f6f2ab448a918", hash);
    TEST_ASSERT_TRUE(MqttDashboard::is_valid_sha256_hex(hash));
    TEST_ASSERT_FALSE(MqttDashboard::is_valid_sha256_hex("short"));
    TEST_ASSERT_FALSE(MqttDashboard::is_valid_sha256_hex(
        "zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"));

    MqttDashboardConfig cfg{};
    cfg.manage_wifi = false;
    cfg.enable_nvs_persistence = false;

    MqttDashboard dash(cfg);

    // Default admin / admin (stored as SHA-256)
    TEST_ASSERT_TRUE(dash.verify_admin_credentials("admin", "admin"));
    TEST_ASSERT_TRUE(dash.verify_admin_hashes(hash, hash));
    TEST_ASSERT_FALSE(dash.verify_admin_credentials("admin", "wrong"));
    TEST_ASSERT_FALSE(dash.verify_admin_credentials("guest", "admin"));

    // Updating admin SHA-256 hashes
    char new_u[65]{};
    char new_p[65]{};
    MqttDashboard::sha256_hex("root", new_u);
    MqttDashboard::sha256_hex("secret123", new_p);

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, dash.update_admin_hashes("bad", new_p));
    TEST_ASSERT_EQUAL(ESP_OK, dash.update_admin_hashes(new_u, new_p));

    TEST_ASSERT_FALSE(dash.verify_admin_credentials("admin", "admin"));
    TEST_ASSERT_TRUE(dash.verify_admin_credentials("root", "secret123"));
}
