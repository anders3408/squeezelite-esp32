#pragma once
#include "esp_err.h"
esp_err_t ir_remote_init(void);

/* Initialize synchronization once during console registration. */
esp_err_t ir_remote_prepare(void);
