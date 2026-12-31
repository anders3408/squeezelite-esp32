#pragma once
#include <stddef.h>
#include <stdint.h>
#include "driver/rmt.h"
#include "ir_remote.h"

#define IR_AEHA_MAX_ITEMS (1U + 16U + IR_AEHA_MAX_BYTES * 8U + 1U)
size_t ir_aeha_encode(uint16_t address, const uint8_t *data, size_t size,
                      rmt_item32_t *items, size_t capacity);
