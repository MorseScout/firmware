# Online Room spike (ticket 13). Requirements must be unconditional, as for
# usb_link: online_room.c compiles to no-ops unless MORSESCOUT_ONLINE_ROOM is
# defined (the -OnlineRoom development build; see the root CMakeLists.txt).
# vail_room.c is pure C, shared with the host tests (tests/test_vail_room.py).
idf_component_register(
    SRCS            "online_room.c" "vail_room.c"
    INCLUDE_DIRS    "include"
    PRIV_REQUIRES   app_logic esp_timer esp_event mbedtls
                    espressif__cjson espressif__esp_websocket_client
)
