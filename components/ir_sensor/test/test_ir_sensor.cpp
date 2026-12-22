#include <cstdio>

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ir_sensor.hpp"
#include "unity.h"

TEST_CASE("IrSensor fails cleanly before init and on nullptr", "[ir][unit]") {
    IrSensor ir(GPIO_NUM_34);
    bool detected = false;

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, ir.read_raw(&detected));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, ir.update(&detected));

    TEST_ASSERT_EQUAL(ESP_OK, ir.init());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, ir.read_raw(nullptr));
    TEST_ASSERT_EQUAL(ESP_OK, ir.deinit());
    TEST_ASSERT_EQUAL(ESP_OK, ir.deinit());  // idempotent
}

TEST_CASE("IrSensor monitors IR_BEFORE (GPIO34) and IR_AFTER (GPIO35) for 10s", "[ir][hw]") {
    IrSensor ir_before(GPIO_NUM_34, true, 50);
    IrSensor ir_after(GPIO_NUM_35, true, 50);

    TEST_ASSERT_EQUAL(ESP_OK, ir_before.init());
    TEST_ASSERT_EQUAL(ESP_OK, ir_after.init());

    printf("\n>>> Dua tay / xe mo hinh qua IR1 (GPIO34) va IR2 (GPIO35) trong 10 giay...\n");

    bool prev_before = !ir_before.is_detected();
    bool prev_after = !ir_after.is_detected();
    const int64_t start_us = esp_timer_get_time();

    while ((esp_timer_get_time() - start_us) < 10LL * 1000 * 1000) {
        bool cur_before = false;
        bool cur_after = false;

        TEST_ASSERT_EQUAL(ESP_OK, ir_before.update(&cur_before));
        TEST_ASSERT_EQUAL(ESP_OK, ir_after.update(&cur_after));

        if (cur_before != prev_before || cur_after != prev_after) {
            printf("IR_BEFORE(34)=%s | IR_AFTER(35)=%s\n",
                   cur_before ? "CO XE" : "TRONG",
                   cur_after ? "CO XE" : "TRONG");
            prev_before = cur_before;
            prev_after = cur_after;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    TEST_ASSERT_EQUAL(ESP_OK, ir_before.deinit());
    TEST_ASSERT_EQUAL(ESP_OK, ir_after.deinit());
}