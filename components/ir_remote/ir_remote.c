/* Asynchronous IR transmission service for ESP-IDF 4.4.x.
 * MIT License.
 */
#include <string.h>
#include <stdbool.h>
#include "driver/rmt.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "globdefs.h"
#include "ir_aeha.h"
#include "ir_remote.h"

#define IR_TX_GPIO GPIO_NUM_4
#define IR_TX_CLK_DIV 80U
#define IR_TX_TASK_STACK 4096
#define IR_TX_TASK_PRIORITY 5

static const char *TAG = "ir_remote";

typedef struct {
    uint16_t address;
    uint8_t data[IR_AEHA_MAX_BYTES];
    uint8_t size;
    uint8_t repeats;
    uint16_t delay_ms;
} ir_job_t;

static QueueHandle_t tx_queue;
static SemaphoreHandle_t init_mutex;
static StaticSemaphore_t init_mutex_storage;
/* Used only by the single IR worker, not by callers. */
static rmt_item32_t tx_items[IR_AEHA_MAX_ITEMS];
static int tx_channel = -1;

static esp_err_t initialize_rmt(void) {
    if (tx_channel >= 0) return ESP_OK;
    int channel = rmt_system_base_tx_channel;
    if (channel < RMT_CHANNEL_0 || channel > RMT_CHANNEL_3) {
        ESP_LOGE(TAG, "No available RMT TX channel: %d", channel);
        return ESP_ERR_NOT_FOUND;
    }
    rmt_config_t cfg = RMT_DEFAULT_CONFIG_TX(IR_TX_GPIO, (rmt_channel_t)channel);
    cfg.clk_div = IR_TX_CLK_DIV;
    cfg.mem_block_num = 1;
    cfg.tx_config.carrier_en = true;
    cfg.tx_config.carrier_freq_hz = 38000;
    cfg.tx_config.carrier_duty_percent = 50;
    cfg.tx_config.carrier_level = RMT_CARRIER_LEVEL_HIGH;
    cfg.tx_config.idle_level = RMT_IDLE_LEVEL_LOW;
    cfg.tx_config.idle_output_en = true;
    esp_err_t err = rmt_config(&cfg);
    if (err != ESP_OK) return err;
    err = rmt_driver_install(cfg.channel, 0, 0);
    if (err != ESP_OK) return err;
    rmt_system_base_tx_channel++;
    tx_channel = channel;
    ESP_LOGI(TAG, "RMT TX ready on GPIO%d, channel %d", IR_TX_GPIO, tx_channel);
    return ESP_OK;
}

static void ir_worker(void *arg) {
    (void)arg;
    ir_job_t job;
    while (true) {
        if (xQueueReceive(tx_queue, &job, portMAX_DELAY) != pdTRUE) continue;
        size_t count = ir_aeha_encode(job.address, job.data, job.size, tx_items, IR_AEHA_MAX_ITEMS);
        if (!count) {
            ESP_LOGE(TAG, "Failed to encode AEHA job");
            continue;
        }
        for (unsigned i = 0; i < job.repeats; ++i) {
            ESP_LOGI(TAG, "Sending AEHA: address=0x%04X, items=%u, repeat=%u/%u", job.address, (unsigned)count, i + 1, job.repeats);
            esp_err_t err = rmt_write_items((rmt_channel_t)tx_channel, tx_items, count, true);
            ESP_LOGI(TAG, "RMT transmission result: %s", esp_err_to_name(err));
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "RMT send failed: %s", esp_err_to_name(err));
                break;
            }
            if (i + 1 < job.repeats && job.delay_ms) {
                TickType_t ticks = pdMS_TO_TICKS(job.delay_ms);
                vTaskDelay(ticks ? ticks : 1);
            }
        }
    }
}

/* Called once when the console registers commands, before concurrent callers exist.
 * This does not initialize RMT or create the worker until the first IR send.
 */
esp_err_t ir_remote_prepare(void) {
    if (!init_mutex) init_mutex = xSemaphoreCreateMutexStatic(&init_mutex_storage);
    return init_mutex ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t ir_remote_init(void) {
    if (!init_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(init_mutex, portMAX_DELAY) != pdTRUE) return ESP_FAIL;
    esp_err_t err = ESP_OK;
    if (!tx_queue) {
        err = initialize_rmt();
        if (err == ESP_OK) {
            QueueHandle_t queue = xQueueCreate(IR_TX_QUEUE_LENGTH, sizeof(ir_job_t));
            if (!queue) err = ESP_ERR_NO_MEM;
            else {
                /* Worker starts with a valid queue; the lock serializes init. */
                tx_queue = queue;
                if (xTaskCreate(ir_worker, "ir_tx", IR_TX_TASK_STACK, NULL,
                                IR_TX_TASK_PRIORITY, NULL) != pdPASS) {
                    tx_queue = NULL;
                    vQueueDelete(queue);
                    err = ESP_ERR_NO_MEM;
                }
            }
        }
    }
    xSemaphoreGive(init_mutex);
    return err;
}

esp_err_t ir_remote_send_aeha(uint16_t address, const uint8_t *data, size_t size,
                              unsigned repeats, unsigned delay_ms) {
    if (!data || !size || size > IR_AEHA_MAX_BYTES || !repeats || repeats > 10 || delay_ms > 5000)
        return ESP_ERR_INVALID_ARG;
    if (!tx_queue) return ESP_ERR_INVALID_STATE;
    ir_job_t job = {
        .address = address, .size = (uint8_t)size,
        .repeats = (uint8_t)repeats, .delay_ms = (uint16_t)delay_ms,
    };
    memcpy(job.data, data, size);
    return xQueueSend(tx_queue, &job, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}
