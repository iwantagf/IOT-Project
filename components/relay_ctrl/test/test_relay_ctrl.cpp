#include <cstdio>

#include "driver/gpio.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "relay_ctrl.hpp"
#include "unity.h"

TEST_CASE("RelayCtrl fails cleanly before init", "[relay][unit]") {
    RelayCtrl relay(GPIO_NUM_26, true);

    TEST_ASSERT_FALSE(relay.is_initialized());
    TEST_ASSERT_FALSE(relay.is_on());
    TEST_ASSERT_EQUAL(GPIO_NUM_26, relay.pin());

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, relay.on());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, relay.off());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, relay.set(true));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, relay.toggle());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, relay.pulse(100));

    // Idempotent deinit before init
    TEST_ASSERT_EQUAL(ESP_OK, relay.deinit());
}

TEST_CASE("RelayCtrl rejects input-only GPIO (GPIO34)", "[relay][unit]") {
    RelayCtrl relay(GPIO_NUM_34, true);

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, relay.init());
    TEST_ASSERT_FALSE(relay.is_initialized());
    TEST_ASSERT_FALSE(relay.is_on());
}

TEST_CASE("RelayCtrl hardware sequence on GPIO26 (Active-LOW)", "[relay][hw]") {
    RelayCtrl relay(GPIO_NUM_26, true);

    TEST_ASSERT_EQUAL(ESP_OK, relay.init());
    TEST_ASSERT_TRUE(relay.is_initialized());
    TEST_ASSERT_FALSE(relay.is_on());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, relay.init());  // double init rejected

    printf("\n>>> Relay GPIO26 ON (1s)...\n");
    TEST_ASSERT_EQUAL(ESP_OK, relay.on());
    TEST_ASSERT_TRUE(relay.is_on());
    vTaskDelay(pdMS_TO_TICKS(1000));

    printf(">>> Relay GPIO26 OFF (1s)...\n");
    TEST_ASSERT_EQUAL(ESP_OK, relay.off());
    TEST_ASSERT_FALSE(relay.is_on());
    vTaskDelay(pdMS_TO_TICKS(1000));

    printf(">>> Relay GPIO26 TOGGLE #1 (ON)...\n");
    TEST_ASSERT_EQUAL(ESP_OK, relay.toggle());
    TEST_ASSERT_TRUE(relay.is_on());
    vTaskDelay(pdMS_TO_TICKS(500));

    printf(">>> Relay GPIO26 TOGGLE #2 (OFF)...\n");
    TEST_ASSERT_EQUAL(ESP_OK, relay.toggle());
    TEST_ASSERT_FALSE(relay.is_on());
    vTaskDelay(pdMS_TO_TICKS(500));

    printf(">>> Relay GPIO26 PULSE (500ms)...\n");
    TEST_ASSERT_EQUAL(ESP_OK, relay.pulse(500));
    TEST_ASSERT_FALSE(relay.is_on());

    TEST_ASSERT_EQUAL(ESP_OK, relay.deinit());
    TEST_ASSERT_FALSE(relay.is_initialized());
    TEST_ASSERT_FALSE(relay.is_on());
    TEST_ASSERT_EQUAL(ESP_OK, relay.deinit());  // idempotent
}
