idf_component_register(SRCS "ir_remote.c" "ir_aeha.c"
                       INCLUDE_DIRS "."
                       REQUIRES services
                       PRIV_REQUIRES driver)
