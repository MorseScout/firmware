# Computer Link (ADR 0006). Requirements must be unconditional: ESP-IDF
# expands them before the board profile's compile definitions are visible.
# usb_link.c compiles to nothing unless MORSESCOUT_USB_LINK is defined (every
# Elecrow build; see the root CMakeLists.txt). vail_link.c is pure C, shared
# with the host tests (tests/test_vail_link.py).
idf_component_register(
    SRCS            "usb_link.c" "vail_link.c"
    INCLUDE_DIRS    "include"
    PRIV_REQUIRES   esp_timer esp_hw_support nvs_flash espressif__esp_tinyusb
)
