idf_component_register(
    SRCS "system_config.c" "system_config_board_profile.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES espressif__cjson lwip
)
