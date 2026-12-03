idf_component_register(
    SRCS "sanotts_engine.c"
         "snt_nano.c"
         "snt_kernels_ref.c"
         "snt_port_esphome.c"
         "nano_lex_g2p.c"
         "nano_lex_tables.c"
    INCLUDE_DIRS "include" "."
    REQUIRES esp_timer esp_psram esp_partition system_config)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    SNT_NANO_FAST_MATH
    SNT_NANO_ACT_F32
    SNT_NANO_F32_ACC4
    SNT_NANO_TR_COL_BLOCK=16
    SNT_NANO_HEAD_TILE=16
    SNT_NANO_TR_FEATURE_MAJOR=1
    NANO_LEX_WITH_SILVER=1)
