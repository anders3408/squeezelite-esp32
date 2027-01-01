#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "ir_remote.h"

#define IR_STORE_MAX_COMMANDS 16
#define IR_STORE_ID_LENGTH 31

/* Stable protocol identifiers for persisted commands. */
typedef enum {
    IR_PROTOCOL_AEHA = 1,
    IR_PROTOCOL_PRONTO = 2,
    IR_PROTOCOL_RAW = 3
} ir_protocol_t;

typedef struct {
    char id[IR_STORE_ID_LENGTH + 1];
    ir_protocol_t protocol;
    uint16_t address;
    uint8_t data[IR_AEHA_MAX_BYTES];
    uint8_t size;
    uint8_t repeats;
    uint16_t delay_ms;
} ir_saved_command_t;

esp_err_t ir_store_list(ir_saved_command_t *out, size_t capacity, size_t *count);
esp_err_t ir_store_get(const char *id, ir_saved_command_t *out);
esp_err_t ir_store_put(const ir_saved_command_t *command);
esp_err_t ir_store_delete(const char *id);
