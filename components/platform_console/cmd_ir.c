/* Named persistent AEHA commands, ESP-IDF 4.4.x, MIT License. */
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
#include "ir_store.h"

/* Additional API implemented in ir_store.c; existing header/API unchanged. */
extern esp_err_t ir_store_init(void);
extern esp_err_t ir_store_put_with_result(const ir_saved_command_t *command, int *outcome);

static bool number(const char *s, unsigned long max, unsigned long *value) {
    if (!s || !*s || *s == '-' || *s == '+') return false;
    char *end = NULL;
    errno = 0;
    unsigned long n = strtoul(s, &end, 0);
    if (errno || !end || *end || n > max) return false;
    *value = n;
    return true;
}
static int nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static bool hex_data(const char *s, uint8_t *bytes, uint8_t *size) {
    if (!s) return false;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    size_t len = strlen(s);
    if (!len || len % 2 || len > IR_AEHA_MAX_BYTES * 2) return false;
    for (size_t i = 0; i < len / 2; ++i) {
        int a = nibble(s[i * 2]), b = nibble(s[i * 2 + 1]);
        if (a < 0 || b < 0) return false;
        bytes[i] = (uint8_t)((a << 4) | b);
    }
    *size = (uint8_t)(len / 2);
    return true;
}
static bool valid_id(const char *id) {
    if (!id) return false;
    size_t n = strnlen(id, IR_STORE_ID_LENGTH + 2);
    if (!n || n > IR_STORE_ID_LENGTH) return false;
    for (size_t i = 0; i < n; ++i) {
        char c = id[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    }
    return true;
}
static void show(const ir_saved_command_t *c) {
    printf("%s %s 0x%04X ", c->id,
           c->protocol == IR_PROTOCOL_AEHA ? "aeha" : "unknown", c->address);
    for (unsigned i = 0; i < c->size; ++i) printf("%02X", c->data[i]);
    printf(" repeats=%u delay_ms=%u\n", c->repeats, c->delay_ms);
}
static int command(int argc, char **argv) {
    if (argc < 2) goto usage;
    esp_err_t err = ESP_OK;
    if (!strcmp(argv[1], "list") && argc == 2) {
        ir_saved_command_t *items = calloc(IR_STORE_MAX_COMMANDS, sizeof(*items));
        if (!items) { printf("IR list: out of memory\n"); return 1; }
        size_t count = 0;
        err = ir_store_list(items, IR_STORE_MAX_COMMANDS, &count);
        if (err == ESP_OK) {
            printf("Stored IR commands: %u\n", (unsigned)count);
            for (size_t i = 0; i < count; ++i) show(&items[i]);
        }
        free(items);
    } else if (!strcmp(argv[1], "show") && argc == 3) {
        if (!valid_id(argv[2])) { printf("Invalid command ID\n"); return 1; }
        ir_saved_command_t c;
        err = ir_store_get(argv[2], &c);
        if (err == ESP_OK) show(&c);
    } else if (!strcmp(argv[1], "delete") && argc == 3) {
        if (!valid_id(argv[2])) { printf("Invalid command ID\n"); return 1; }
        err = ir_store_delete(argv[2]);
        if (err == ESP_OK) printf("Deleted %s\n", argv[2]);
    } else if (!strcmp(argv[1], "send") && argc == 3) {
        if (!valid_id(argv[2])) { printf("Invalid command ID\n"); return 1; }
        ir_saved_command_t c;
        err = ir_store_get(argv[2], &c);
        if (err == ESP_OK && c.protocol != IR_PROTOCOL_AEHA) err = ESP_ERR_NOT_SUPPORTED;
        if (err == ESP_OK) err = ir_remote_init();
        if (err == ESP_OK) err = ir_remote_send_aeha(c.address, c.data, c.size, c.repeats, c.delay_ms);
        if (err == ESP_OK) printf("Queued %s\n", argv[2]);
    } else if (!strcmp(argv[1], "add") && argc == 8) {
        ir_saved_command_t c = {0};
        unsigned long address, repeats, delay;
        if (!valid_id(argv[2])) { printf("Invalid ID (use a-z, 0-9, underscore; max 31)\n"); return 1; }
        if (strcmp(argv[3], "aeha") != 0) {
            printf("Unsupported protocol '%s'. Currently supported: aeha.\n", argv[3]);
            return 1;
        }
        c.protocol = IR_PROTOCOL_AEHA;
        if (!number(argv[4], 65535, &address) ||
            !hex_data(argv[5], c.data, &c.size) ||
            !number(argv[6], 10, &repeats) || !repeats ||
            !number(argv[7], 5000, &delay)) {
            printf("Invalid AEHA parameters: address 0..65535, even-length hex data (1..35 bytes), repeats 1..10, delay 0..5000 ms\n");
            return 1;
        }
        strcpy(c.id, argv[2]);
        c.address = (uint16_t)address;
        c.repeats = (uint8_t)repeats;
        c.delay_ms = (uint16_t)delay;
        int outcome = -1;
        err = ir_store_put_with_result(&c, &outcome);
        if (err == ESP_OK) {
            const char *status = outcome == 0 ? "Created" : outcome == 1 ? "Updated" : "Unchanged";
            printf("%s %s%s\n", status, c.id, outcome == 2 ? " (no flash write)" : "");
            show(&c);
        }
    } else goto usage;
    if (err != ESP_OK) {
        printf("IR command failed: %s\n", esp_err_to_name(err));
        return 1;
    }
    return 0;
usage:
    printf("Usage:\n"
           "  ir list\n"
           "  ir show <id>\n"
           "  ir add <id> <protocol> <address> <hexdata> <repeats> <delay_ms>\n"
           "  ir send <id>\n"
           "  ir delete <id>\n"
           "Supported protocol: aeha. IDs: lowercase letters, digits, underscore (max 31).\n");
    return 1;
}
void register_ir(void) {
    esp_err_t err = ir_store_init();
    if (err != ESP_OK) { printf("IR storage initialization failed: %s\n", esp_err_to_name(err)); return; }
    const esp_console_cmd_t cmd = {
        .command = "ir", .help = "Manage persistent IR commands (ir list/add/send/show/delete)",
        .hint = NULL, .func = command,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
}
