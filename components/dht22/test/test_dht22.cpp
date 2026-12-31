#include "dht22.hpp"
#include "unity.h"

TEST_CASE("DHT22 decode valid positive and negative frames", "[dht22][unit]") {
    // 65.2% RH (0x028C), 28.5 C (0x011D), checksum = 0x02+0x8C+0x01+0x1D = 0xAC
    const uint8_t frame1[5] = {0x02, 0x8C, 0x01, 0x1D, 0xAC};
    float temp = 0.0f;
    float hum = 0.0f;
    TEST_ASSERT_TRUE(Dht22Sensor::decode_frame(frame1, &temp, &hum));
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 28.5f, temp);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 65.2f, hum);

    // Bad checksum must fail
    const uint8_t bad_frame[5] = {0x02, 0x8C, 0x01, 0x1D, 0xAD};
    TEST_ASSERT_FALSE(Dht22Sensor::decode_frame(bad_frame, &temp, &hum));
}

TEST_CASE("DHT22 fails cleanly before init", "[dht22][unit]") {
    Dht22Sensor dht(GPIO_NUM_32);
    Dht22Reading r{};
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, dht.read(&r));
    TEST_ASSERT_FALSE(dht.is_fire_alert());
}
