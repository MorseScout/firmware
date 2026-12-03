idf_component_register(
    SRCS "diagnostic_service.c"
    INCLUDE_DIRS "include"
    REQUIRES system_config esp_timer esp_hw_support
)
