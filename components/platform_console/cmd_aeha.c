/* AEHA Telnet command. IR hardware and encoding live in ir_remote. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_console.h"
#include "esp_err.h"
#include "ir_remote.h"
#include "ir_remote_init.h"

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
    if (!n || (n & 1) || n > IR_AEHA_MAX_BYTES * 2) return false;
    for (size_t i = 0; i < n / 2; ++i) {
        int high = hex_digit(text[2 * i]);
        int low = hex_digit(text[2 * i + 1]);
        if (high < 0 || low < 0) return false;
        bytes[i] = (uint8_t)((high << 4) | low);
    }
    *len = n / 2;
    return true;
}

static int cmd_aeha(int argc, char **argv) {
    if (argc < 3 || argc > 5) {
        printf("Usage: aeha <address> <hexdata> [repeats=1] [delay_ms=1000]\n"
               "Example: aeha 0x2A4C 028C008E\n"
               "Example: aeha 0x2A4C 02840086 2 1000\n");
        return 1;
    }
    unsigned long address = 0, repeats = 1, delay = 1000;
    uint8_t data[IR_AEHA_MAX_BYTES];
    size_t size = 0;
    if (!parse_number(argv[1], UINT16_MAX, &address) ||
        !parse_bytes(argv[2], data, &size) ||
        (argc >= 4 && (!parse_number(argv[3], 10U, &repeats) || repeats == 0)) ||
        (argc >= 5 && !parse_number(argv[4], 5000U, &delay))) {
        printf("Invalid AEHA parameters (max %u bytes, %u repeats, %u ms delay)\n",
               IR_AEHA_MAX_BYTES, 10U, 5000U);
        return 1;
    }
    esp_err_t err = ir_remote_init();
    if (err == ESP_OK) err = ir_remote_send_aeha((uint16_t)address, data, size, repeats, delay);
    if (err != ESP_OK) {
        printf("AEHA queueing failed: %s\n", esp_err_to_name(err));
        return 1;
    }
    printf("AEHA queued: address=0x%04lX bytes=%u repeats=%lu\n",
           address, (unsigned)size, repeats);
    return 0;
}

void register_aeha(void) {
    esp_err_t init_err = ir_remote_prepare();
    if (init_err != ESP_OK) {
        printf("IR initialization failed: %s\n", esp_err_to_name(init_err));
        return;
    }
    const esp_console_cmd_t command = {
        .command = "aeha",
        .help = "Send AEHA IR: aeha <address> <hexdata> [repeats] [delay_ms]",
        .hint = NULL,
        .func = &cmd_aeha,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&command));
}
