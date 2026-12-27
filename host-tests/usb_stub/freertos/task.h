#include <stdbool.h>
#include "freertos/FreeRTOS.h"
void vTaskDelay(uint32_t t);
#define vTaskDelete(t) (void)(t)
#define xTaskGetCurrentTaskHandle() ((TaskHandle_t)1)
#define uxTaskGetStackHighWaterMark(t) 1000u
