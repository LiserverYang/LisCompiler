#include <stdint.h>

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

extern int32_t lis_blink_cycle(int32_t pin);
extern int32_t lis_runtime_check(void);

void lis_delay_ms(int32_t milliseconds)
{
    vTaskDelay(pdMS_TO_TICKS((uint32_t)milliseconds));
}

void app_main(void)
{
    const gpio_num_t pin = CONFIG_LIS_BLINK_GPIO;
    ESP_ERROR_CHECK(lis_runtime_check());
    ESP_ERROR_CHECK(gpio_set_direction(pin, GPIO_MODE_OUTPUT));

    ESP_ERROR_CHECK(lis_blink_cycle(pin));
    ESP_LOGI("lis_blink", "Lis completed a blink cycle on GPIO %d", (int)pin);
    while (1) {
        ESP_ERROR_CHECK(lis_blink_cycle(pin));
    }
}
