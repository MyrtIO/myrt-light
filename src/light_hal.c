#include "light_hal.h"

#include <string.h>
#include "driver/rmt.h"
#include "esp_attr.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"

#define LIGHT_HAL_RMT_CHANNEL RMT_CHANNEL_0
#define LIGHT_HAL_RMT_CLK_DIV 8U /* 80 MHz APB / 8 = 100 ns per tick */
#define LIGHT_HAL_WS2812_T0H_TICKS 4U
#define LIGHT_HAL_WS2812_T0L_TICKS 8U
#define LIGHT_HAL_WS2812_T1H_TICKS 8U
#define LIGHT_HAL_WS2812_T1L_TICKS 4U
#define LIGHT_HAL_WS2812_RESET_TICKS 500U

_Static_assert(sizeof(rgb_t) == 3, "rgb_t must stay tightly packed for RMT output");

static const char *TAG = "LightHAL";
static DRAM_ATTR rgb_t raw_leds[CONFIG_LIGHT_LED_MAX_COUNT];
static bool s_rmt_ready = false;
static bool s_show_error_logged = false;

static void IRAM_ATTR light_hal_translate(const void *src, rmt_item32_t *dest,
                                         size_t src_size, size_t wanted_num,
                                         size_t *translated_size, size_t *item_num) {
    const uint8_t *bytes = src;
    size_t count = 0;
    size_t items = 0;
    if (src != NULL && dest != NULL) {
        while (count < src_size && items + 8 <= wanted_num) {
            uint8_t byte = bytes[count++];
            for (uint8_t mask = 0x80; mask != 0; mask >>= 1) {
                dest[items++] = (rmt_item32_t){
                    .level0 = 1,
                    .duration0 = (byte & mask) ? LIGHT_HAL_WS2812_T1H_TICKS
                                               : LIGHT_HAL_WS2812_T0H_TICKS,
                    .level1 = 0,
                    .duration1 = (byte & mask) ? LIGHT_HAL_WS2812_T1L_TICKS
                                               : LIGHT_HAL_WS2812_T0L_TICKS,
                };
            }
        }
        /* The driver passes the remaining bytes on each translator call. */
        if (count == src_size && items != 0) {
            dest[items - 1].duration1 += LIGHT_HAL_WS2812_RESET_TICKS;
        }
    }
    *translated_size = count;
    *item_num = items;
}

void light_hal_set_pixel(uint16_t i, rgb_t c) {
    raw_leds[i] = c;
}

rgb_t light_hal_get_pixel(uint16_t i) {
    return raw_leds[i];
}

void light_hal_show(void) {
    if (!s_rmt_ready) {
        return;
    }
    esp_err_t err = rmt_write_sample(LIGHT_HAL_RMT_CHANNEL,
                                     (const uint8_t *)raw_leds, sizeof(raw_leds), true);
    if (err != ESP_OK && !s_show_error_logged) {
        s_show_error_logged = true;
        ESP_LOGE(TAG, "rmt transmit failed: %s", esp_err_to_name(err));
    }
}

void light_hal_init(void) {
    memset(raw_leds, 0, sizeof(raw_leds));
    s_show_error_logged = false;
    if (s_rmt_ready) {
        light_hal_show();
        return;
    }

    rmt_config_t config = RMT_DEFAULT_CONFIG_TX(CONFIG_LIGHT_CTL_GPIO,
                                                LIGHT_HAL_RMT_CHANNEL);
    config.clk_div = LIGHT_HAL_RMT_CLK_DIV;
    esp_err_t err = rmt_config(&config);
    if (err == ESP_OK) {
        err = rmt_driver_install(LIGHT_HAL_RMT_CHANNEL, 0, ESP_INTR_FLAG_IRAM);
        if (err == ESP_OK) {
            err = rmt_translator_init(LIGHT_HAL_RMT_CHANNEL, light_hal_translate);
            if (err != ESP_OK) {
                rmt_driver_uninstall(LIGHT_HAL_RMT_CHANNEL);
            }
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "rmt init failed: %s", esp_err_to_name(err));
        return;
    }

    s_rmt_ready = true;
    light_hal_show();
    ESP_LOGI(TAG, "rmt strip ready gpio=%d bytes=%u", CONFIG_LIGHT_CTL_GPIO,
             (unsigned)sizeof(raw_leds));
}
