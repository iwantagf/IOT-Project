#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "servo_barrier.hpp"
#include "unity.h"

TEST_CASE("Servo360 speed_to_duty calculation", "[servo]") {
    // -100% -> 500us / 20000us * 16384 = 409
    TEST_ASSERT_EQUAL_UINT32(409, ServoBarrier::speed_to_duty(-100, 1500, 1000));
    // 0%    -> 1500us / 20000us * 16384 = 1228
    TEST_ASSERT_EQUAL_UINT32(1228, ServoBarrier::speed_to_duty(0, 1500, 1000));
    // +100% -> 2500us / 20000us * 16384 = 2048
    TEST_ASSERT_EQUAL_UINT32(2048, ServoBarrier::speed_to_duty(100, 1500, 1000));
}

TEST_CASE("Servo360 fails cleanly before init", "[servo]") {
    ServoBarrier barrier;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, barrier.set_speed(25));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, barrier.stop());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, barrier.open());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, barrier.close());
}

TEST_CASE("Servo360 barrier open and close hardware test", "[servo][hw]") {
    BarrierConfig cfg{};
    cfg.pwm_pin = GPIO_NUM_25;
    cfg.open_speed = 25;
    cfg.close_speed = -25;
    cfg.open_time_ms = 300;
    cfg.close_time_ms = 280;

    ServoBarrier barrier(cfg);
    TEST_ASSERT_EQUAL(ESP_OK, barrier.init());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, barrier.init());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, barrier.set_speed(101));
    TEST_ASSERT_FALSE(barrier.is_open());

    // Mở barie
    TEST_ASSERT_EQUAL(ESP_OK, barrier.open());
    TEST_ASSERT_TRUE(barrier.is_open());
    vTaskDelay(pdMS_TO_TICKS(1500));

    // Đóng barie
    TEST_ASSERT_EQUAL(ESP_OK, barrier.close());
    TEST_ASSERT_FALSE(barrier.is_open());
    vTaskDelay(pdMS_TO_TICKS(500));

    TEST_ASSERT_EQUAL(ESP_OK, barrier.deinit());
}