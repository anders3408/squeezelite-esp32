#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define IR_AEHA_MAX_BYTES 35
#define IR_TX_QUEUE_LENGTH 8

/* Queues a copy of the request; returns immediately, without waiting for transmission.
 * ESP_ERR_TIMEOUT indicates a full queue. Errors during RMT transmission are logged.
 */
esp_err_t ir_remote_send_aeha(uint16_t address, const uint8_t *data, size_t size,
                              unsigned repeats, unsigned delay_ms);
