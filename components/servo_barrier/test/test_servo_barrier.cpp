#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "servo_barrier.hpp"
#include "unity.h"

TEST_CASE("Servo angle_to_duty calculation", "[servo]") {
    TEST_ASSERT_EQUAL_UINT32(409, ServoBarrier::angle_to_duty(0, 500, 2500));
    TEST_ASSERT_EQUAL_UINT32(1228, ServoBarrier::angle_to_duty(90, 500, 2500));
    TEST_ASSERT_EQUAL_UINT32(2048, ServoBarrier::angle_to_duty(180, 500, 2500));
}

TEST_CASE("Servo fails cleanly before init", "[servo]") {
    ServoBarrier barrier(GPIO_NUM_25);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, barrier.set_angle(90));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, barrier.open());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, barrier.close());
}

TEST_CASE("Servo barrier open and close hardware test", "[servo][hw]") {
    ServoBarrier barrier(GPIO_NUM_25, LEDC_CHANNEL_0, LEDC_TIMER_0, 0, 90);

    TEST_ASSERT_EQUAL(ESP_OK, barrier.init());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, barrier.init());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, barrier.set_angle(181));
    TEST_ASSERT_FALSE(barrier.is_open());

    // Mở thanh chắn (0 -> 90 độ mượt)
    TEST_ASSERT_EQUAL(ESP_OK, barrier.open(true));
    TEST_ASSERT_TRUE(barrier.is_open());
    TEST_ASSERT_EQUAL_UINT8(90, barrier.current_angle());
    vTaskDelay(pdMS_TO_TICKS(1500));

    // Đóng thanh chắn (90 -> 0 độ mượt)
    TEST_ASSERT_EQUAL(ESP_OK, barrier.close(true));
    TEST_ASSERT_FALSE(barrier.is_open());
    TEST_ASSERT_EQUAL_UINT8(0, barrier.current_angle());
    vTaskDelay(pdMS_TO_TICKS(500));

    TEST_ASSERT_EQUAL(ESP_OK, barrier.deinit());
}