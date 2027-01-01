/* Persistent IR commands. ESP-IDF 4.4.x, MIT License.
 * NVS format is unchanged: settings/ir_remote/commands, version 2.
 */
#include <stdbool.h>
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "ir_store.h"

#define IR_STORE_MAGIC 0x49524331UL
#define IR_STORE_VERSION 2U
#define IR_STORE_PARTITION "settings"
#define IR_STORE_NAMESPACE "ir_remote"
#define IR_STORE_KEY "commands"

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t count;
    ir_saved_command_t commands[IR_STORE_MAX_COMMANDS];
} ir_store_blob_t;

static ir_store_blob_t scratch;
static StaticSemaphore_t mutex_storage;
static SemaphoreHandle_t mutex;
static const char *TAG = "ir_store";

/* Called once from register_ir() before commands become available. */
esp_err_t ir_store_init(void) {
    if (mutex) return ESP_OK;
    mutex = xSemaphoreCreateMutexStatic(&mutex_storage);
    return mutex ? ESP_OK : ESP_ERR_NO_MEM;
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
static esp_err_t acquire(void) {
    if (!mutex) return ESP_ERR_INVALID_STATE;
    return xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE ? ESP_OK : ESP_FAIL;
}
static void release(void) { xSemaphoreGive(mutex); }
/* Validate flash data before exposing it to string functions or the IR worker. */
static bool valid_records(const ir_store_blob_t *blob) {
    for (size_t i = 0; i < blob->count; ++i) {
        const ir_saved_command_t *c = &blob->commands[i];
        if (!memchr(c->id, '\0', sizeof(c->id)) || !valid_id(c->id) ||
            c->protocol != IR_PROTOCOL_AEHA || !c->size ||
            c->size > IR_AEHA_MAX_BYTES || !c->repeats ||
            c->repeats > 10 || c->delay_ms > 5000) return false;
        for (size_t j = 0; j < i; ++j)
            if (strcmp(c->id, blob->commands[j].id) == 0) return false;
    }
    return true;
}

static esp_err_t read_blob(nvs_handle_t handle) {
    memset(&scratch, 0, sizeof(scratch));
    size_t length = sizeof(scratch);
    esp_err_t err = nvs_get_blob(handle, IR_STORE_KEY, &scratch, &length);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        scratch.magic = IR_STORE_MAGIC;
        scratch.version = IR_STORE_VERSION;
        return ESP_OK;
    }
    if (err != ESP_OK) return err;
    if (length != sizeof(scratch) || scratch.magic != IR_STORE_MAGIC ||
        scratch.version != IR_STORE_VERSION || scratch.count > IR_STORE_MAX_COMMANDS ||
        !valid_records(&scratch)) {
        ESP_LOGE(TAG, "Incompatible IR command storage format");
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}
static esp_err_t open_store(nvs_handle_t *handle) {
    esp_err_t err = nvs_open_from_partition(IR_STORE_PARTITION, IR_STORE_NAMESPACE,
                                            NVS_READWRITE, handle);
    if (err != ESP_OK) return err;
    err = read_blob(*handle);
    if (err != ESP_OK) nvs_close(*handle);
    return err;
}
static int index_of(const char *id) {
    for (unsigned i = 0; i < scratch.count; ++i)
        if (strcmp(scratch.commands[i].id, id) == 0) return (int)i;
    return -1;
}
static esp_err_t write_blob(nvs_handle_t handle) {
    esp_err_t err = nvs_set_blob(handle, IR_STORE_KEY, &scratch, sizeof(scratch));
    if (err == ESP_OK) err = nvs_commit(handle);
    return err;
}
static bool same_command(const ir_saved_command_t *a, const ir_saved_command_t *b) {
    return strcmp(a->id, b->id) == 0 &&
           a->protocol == b->protocol && a->address == b->address &&
           a->size == b->size && a->repeats == b->repeats &&
           a->delay_ms == b->delay_ms &&
           memcmp(a->data, b->data, a->size) == 0;
}

esp_err_t ir_store_list(ir_saved_command_t *out, size_t capacity, size_t *count) {
    if (!count || (!out && capacity)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = acquire();
    if (err != ESP_OK) return err;
    nvs_handle_t handle;
    err = open_store(&handle);
    if (err == ESP_OK) {
        *count = scratch.count;
        if (capacity < scratch.count) err = ESP_ERR_INVALID_SIZE;
        else if (scratch.count) memcpy(out, scratch.commands, scratch.count * sizeof(*out));
        nvs_close(handle);
    }
    release();
    return err;
}
esp_err_t ir_store_get(const char *id, ir_saved_command_t *out) {
    if (!valid_id(id) || !out) return ESP_ERR_INVALID_ARG;
    esp_err_t err = acquire();
    if (err != ESP_OK) return err;
    nvs_handle_t handle;
    err = open_store(&handle);
    if (err == ESP_OK) {
        int i = index_of(id);
        if (i < 0) err = ESP_ERR_NOT_FOUND;
        else *out = scratch.commands[i];
        nvs_close(handle);
    }
    release();
    return err;
}
/* outcome: 0 = created, 1 = updated, 2 = unchanged (no flash write).
 * Keep existing ir_store_put() API for any other callers.
 */
esp_err_t ir_store_put_with_result(const ir_saved_command_t *command, int *outcome) {
    if (!command || !outcome || !valid_id(command->id) || !command->size ||
        command->size > IR_AEHA_MAX_BYTES || command->protocol != IR_PROTOCOL_AEHA ||
        !command->repeats || command->repeats > 10 || command->delay_ms > 5000)
        return ESP_ERR_INVALID_ARG;
    esp_err_t err = acquire();
    if (err != ESP_OK) return err;
    nvs_handle_t handle;
    err = open_store(&handle);
    if (err == ESP_OK) {
        int i = index_of(command->id);
        if (i >= 0 && same_command(&scratch.commands[i], command)) {
            *outcome = 2;
            /* Intentionally no nvs_set_blob or nvs_commit. */
        } else if (i < 0 && scratch.count == IR_STORE_MAX_COMMANDS) {
            err = ESP_ERR_NO_MEM;
        } else {
            int action = i < 0 ? 0 : 1;
            if (i < 0) i = scratch.count++;
            scratch.commands[i] = *command;
            err = write_blob(handle);
            if (err == ESP_OK) *outcome = action;
        }
        nvs_close(handle);
    }
    release();
    return err;
}
esp_err_t ir_store_put(const ir_saved_command_t *command) {
    int ignored = 0;
    return ir_store_put_with_result(command, &ignored);
}
esp_err_t ir_store_delete(const char *id) {
    if (!valid_id(id)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = acquire();
    if (err != ESP_OK) return err;
    nvs_handle_t handle;
    err = open_store(&handle);
    if (err == ESP_OK) {
        int i = index_of(id);
        if (i < 0) err = ESP_ERR_NOT_FOUND;
        else {
            for (unsigned j = (unsigned)i; j + 1 < scratch.count; ++j)
                scratch.commands[j] = scratch.commands[j + 1];
            memset(&scratch.commands[--scratch.count], 0, sizeof(scratch.commands[0]));
            err = write_blob(handle);
        }
        nvs_close(handle);
    }
    release();
    return err;
}
