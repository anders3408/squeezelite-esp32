idf_component_register(SRCS "ir_remote.c" "ir_aeha.c" "ir_store.c"
                       INCLUDE_DIRS "."
                       REQUIRES services
                       PRIV_REQUIRES driver nvs_flash)
