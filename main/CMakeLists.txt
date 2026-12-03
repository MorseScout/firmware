idf_component_register(
    SRCS            "main.c"
    INCLUDE_DIRS    "."
    # usb_link compiles to nothing outside Elecrow builds, online_room outside
    # the -OnlineRoom development build.
    REQUIRES        board_support ui app_logic nvs_flash system_config diagnostic_service usb_link
                    online_room
)
