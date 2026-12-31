/* Generic AEHA IR transmission console command for ESP-IDF 4.4.x.
 * Copyright (c) 2026. MIT License.
 */
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/rmt.h"
#include "esp_console.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "globdefs.h"

#define AEHA_GPIO GPIO_NUM_4
#define AEHA_UNIT_US 425U
#define AEHA_MAX_BYTES 35U
#define AEHA_MAX_REPEATS 10U
#define AEHA_MAX_DELAY_MS 5000U
#define AEHA_RMT_TICK_DIV 80U /* 80 MHz APB / 80 = 1 MHz */
#define AEHA_MAX_ITEMS (1U + 16U + AEHA_MAX_BYTES * 8U + 1U)

static const char *TAG = "aeha_tx";
static int tx_channel = -1;

static bool parse_number(const char *text, unsigned long max, unsigned long *out) {
    if (!text || !*text || *text == '-' || *text == '+') return false;
    errno = 0;
    char *end = NULL;
    unsigned long n = strtoul(text, &end, 0);
    if (errno || !end || *end || n > max) return false;
    *out = n;
    return true;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Accept contiguous hex (02840086), optionally prefixed with 0x. */
static bool parse_bytes(const char *text, uint8_t *bytes, size_t *len) {
    if (!text) return false;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) text += 2;
    size_t n = strlen(text);
    if (!n || (n & 1) || n > AEHA_MAX_BYTES * 2) return false;
    for (size_t i = 0; i < n / 2; ++i) {
        int high = hex_digit(text[2 * i]);
        int low = hex_digit(text[2 * i + 1]);
        if (high < 0 || low < 0) return false;
        bytes[i] = (uint8_t)((high << 4) | low);
    }
    *len = n / 2;
    return true;
}

static rmt_item32_t symbol(uint32_t mark_us, uint32_t space_us) {
    rmt_item32_t item = {
        .duration0 = mark_us, .level0 = 1,
        .duration1 = space_us, .level1 = 0,
    };
    return item;
}

static esp_err_t initialize_tx(void) {
    if (tx_channel >= 0) return ESP_OK;
    /* Squeezelite manages RMT allocation through a shared channel counter. */
    int channel = rmt_system_base_tx_channel;
    if (channel < RMT_CHANNEL_0 || channel > RMT_CHANNEL_3) {
        ESP_LOGE(TAG, "No available RMT TX channel (next=%d)", channel);
        return ESP_ERR_NOT_FOUND;
    }
    rmt_config_t config = RMT_DEFAULT_CONFIG_TX(AEHA_GPIO, (rmt_channel_t)channel);
    config.clk_div = AEHA_RMT_TICK_DIV;
    config.mem_block_num = 1;
    config.tx_config.carrier_en = true;
    config.tx_config.carrier_freq_hz = 38000;
    config.tx_config.carrier_duty_percent = 50;
    config.tx_config.carrier_level = RMT_CARRIER_LEVEL_HIGH;
    config.tx_config.idle_level = RMT_IDLE_LEVEL_LOW;
    config.tx_config.idle_output_en = true;
    esp_err_t err = rmt_config(&config);
    if (err != ESP_OK) return err;
    err = rmt_driver_install(config.channel, 0, 0);
    if (err != ESP_OK) return err;
    rmt_system_base_tx_channel++;
    tx_channel = channel;
    ESP_LOGI(TAG, "AEHA transmitter initialized on GPIO%d, RMT channel %d", AEHA_GPIO, tx_channel);
    return ESP_OK;
}

static esp_err_t transmit_aeha(uint16_t address, const uint8_t *data, size_t size,
                               unsigned repeats, unsigned delay_ms) {
    esp_err_t err = initialize_tx();
    if (err != ESP_OK) return err;
    rmt_item32_t items[AEHA_MAX_ITEMS];
    size_t count = 0;
    items[count++] = symbol(AEHA_UNIT_US * 8, AEHA_UNIT_US * 4);
    /* ESPHome AEHA encoder transmits address and payload MSB first. */
    for (int bit = 15; bit >= 0; --bit)
        items[count++] = symbol(AEHA_UNIT_US, (address & (1U << bit)) ? AEHA_UNIT_US * 3 : AEHA_UNIT_US);
    for (size_t i = 0; i < size; ++i)
        for (int bit = 7; bit >= 0; --bit)
            items[count++] = symbol(AEHA_UNIT_US, (data[i] & (1U << bit)) ? AEHA_UNIT_US * 3 : AEHA_UNIT_US);
    /* Final mark, then stop RMT output at idle low. */
    items[count++] = symbol(AEHA_UNIT_US, 0);
    for (unsigned i = 0; i < repeats; ++i) {
        err = rmt_write_items((rmt_channel_t)tx_channel, items, count, true);
        if (err != ESP_OK) return err;
        if (i + 1 < repeats && delay_ms)
            vTaskDelay(pdMS_TO_TICKS(delay_ms) > 0 ? pdMS_TO_TICKS(delay_ms) : 1);
    }
    return ESP_OK;
}

static int cmd_aeha(int argc, char **argv) {
    if (argc < 3 || argc > 5) {
        printf("Usage: aeha <address> <hexdata> [repeats=1] [delay_ms=1000]\n"
               "Example: aeha 0x2A4C 028C008E\n"
               "Example: aeha 0x2A4C 02840086 2 1000\n");
        return 1;
    }
    unsigned long address = 0, repeats = 1, delay = 1000;
    uint8_t data[AEHA_MAX_BYTES];
    size_t size = 0;
    if (!parse_number(argv[1], UINT16_MAX, &address) ||
        !parse_bytes(argv[2], data, &size) ||
        (argc >= 4 && (!parse_number(argv[3], AEHA_MAX_REPEATS, &repeats) || repeats == 0)) ||
        (argc >= 5 && !parse_number(argv[4], AEHA_MAX_DELAY_MS, &delay))) {
        printf("Invalid AEHA parameters (max %u bytes, %u repeats, %u ms delay)\n",
               AEHA_MAX_BYTES, AEHA_MAX_REPEATS, AEHA_MAX_DELAY_MS);
        return 1;
    }
    esp_err_t err = transmit_aeha((uint16_t)address, data, size, repeats, delay);
    if (err != ESP_OK) {
        printf("AEHA transmission failed: %s\n", esp_err_to_name(err));
        return 1;
    }
    printf("AEHA transmitted: address=0x%04lX bytes=%u repeats=%lu\n",
           address, (unsigned)size, repeats);
    return 0;
}

void register_aeha(void) {
    const esp_console_cmd_t command = {
        .command = "aeha",
        .help = "Send AEHA IR: aeha <address> <hexdata> [repeats] [delay_ms]",
        .hint = NULL,
        .func = &cmd_aeha,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&command));
}
