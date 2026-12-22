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

    dash.set_whitelist_required(false);
    TEST_ASSERT_TRUE(dash.is_card_authorized(uid2));

    dash.increment_occupied();
    dash.increment_occupied();
    dash.increment_occupied();
    dash.increment_occupied();
    TEST_ASSERT_EQUAL_UINT8(3, dash.get_status().occupied_slots);

    dash.decrement_occupied();
    TEST_ASSERT_EQUAL_UINT8(2, dash.get_status().occupied_slots);
}
