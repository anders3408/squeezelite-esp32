/* AEHA waveform encoder. Preserves the timings and bit ordering of the
 * validated Squeezelite AEHA milestone-1 transmitter.
 * MIT License.
 */
#include "ir_aeha.h"

#define AEHA_UNIT_US 425U

static rmt_item32_t pulse(uint32_t mark_us, uint32_t space_us) {
    rmt_item32_t item = {
        .duration0 = mark_us, .level0 = 1,
        .duration1 = space_us, .level1 = 0,
    };
    return item;
}

size_t ir_aeha_encode(uint16_t address, const uint8_t *data, size_t size,
                      rmt_item32_t *items, size_t capacity) {
    size_t needed = 1U + 16U + size * 8U + 1U;
    if (!items || !data || !size || size > IR_AEHA_MAX_BYTES || capacity < needed) return 0;
    size_t count = 0;
    items[count++] = pulse(AEHA_UNIT_US * 8, AEHA_UNIT_US * 4);
    for (int bit = 15; bit >= 0; --bit)
        items[count++] = pulse(AEHA_UNIT_US, (address & (1U << bit)) ? AEHA_UNIT_US * 3 : AEHA_UNIT_US);
    for (size_t i = 0; i < size; ++i)
        for (int bit = 7; bit >= 0; --bit)
            items[count++] = pulse(AEHA_UNIT_US, (data[i] & (1U << bit)) ? AEHA_UNIT_US * 3 : AEHA_UNIT_US);
    items[count++] = pulse(AEHA_UNIT_US, 0);
    return count;
}
