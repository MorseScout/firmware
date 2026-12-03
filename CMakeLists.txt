# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.22)

option(MORSESCOUT_C6_UPDATE_TEST_CONTROLS "Enable temporary SD-card C6 acceptance-test controls" OFF)
set(MORSESCOUT_C6_TEST_RELEASE "" CACHE STRING "Stable P4 identity for a C6 acceptance pair")
if(MORSESCOUT_C6_UPDATE_TEST_CONTROLS AND NOT MORSESCOUT_C6_TEST_RELEASE)
    message(FATAL_ERROR "Temporary C6 controls require an explicit TEST-A/TEST-B release identity")
endif()
if(MORSESCOUT_C6_TEST_RELEASE)
    if(NOT MORSESCOUT_C6_UPDATE_TEST_CONTROLS OR
       NOT MORSESCOUT_C6_TEST_RELEASE MATCHES "^MorseScout-P4-TEST-[AB]$")
        message(FATAL_ERROR "A C6 test release requires test controls and an explicit TEST-A/TEST-B identity")
    endif()
    set(PROJECT_VER "${MORSESCOUT_C6_TEST_RELEASE}")
endif()

set(BOARD_PROFILE "" CACHE STRING "Target board profile: waveshare or elecrow")
set_property(CACHE BOARD_PROFILE PROPERTY STRINGS waveshare elecrow)

if(NOT BOARD_PROFILE MATCHES "^(waveshare|elecrow)$")
    message(FATAL_ERROR
        "BOARD_PROFILE must be selected explicitly: "
        "idf.py -B build-waveshare -D BOARD_PROFILE=waveshare reconfigure, or "
        "idf.py -B build-elecrow -D BOARD_PROFILE=elecrow reconfigure")
endif()

if(MORSESCOUT_C6_UPDATE_TEST_CONTROLS AND NOT BOARD_PROFILE STREQUAL "elecrow")
    message(FATAL_ERROR "C6 acceptance controls are Elecrow-only")
endif()

# Battery-calibration power test harness (work/ideas/elecrow-battery-soc-estimator,
# TF-FR-001). A test build only: it lives in its own build directory so a
# release tree can never carry the harness.
option(MORSESCOUT_POWER_TEST "Build the opt-in power test harness (never a release)" OFF)
if(MORSESCOUT_POWER_TEST AND NOT BOARD_PROFILE STREQUAL "elecrow")
    message(FATAL_ERROR "The power test harness is Elecrow-only")
endif()
if(MORSESCOUT_POWER_TEST AND NOT CMAKE_BINARY_DIR MATCHES "-powertest$")
    message(FATAL_ERROR
        "MORSESCOUT_POWER_TEST requires a build directory ending in -powertest; "
        "use tools/board-build.ps1 -Board elecrow -PowerTest")
endif()

# Battery-only failure capture. This variant keeps the production estimator
# running but suppresses its automatic sleep request and journals the evidence
# to SD, so USB does not have to remain attached during reproduction.
option(MORSESCOUT_BATTERY_DIAGNOSTIC
    "Build the on-device battery/Wi-Fi diagnostic journal (never a release)" OFF)
if(MORSESCOUT_BATTERY_DIAGNOSTIC AND NOT BOARD_PROFILE STREQUAL "elecrow")
    message(FATAL_ERROR "The battery diagnostic is Elecrow-only")
endif()
if(MORSESCOUT_BATTERY_DIAGNOSTIC AND
   NOT CMAKE_BINARY_DIR MATCHES "-battery-diagnostic$")
    message(FATAL_ERROR
        "MORSESCOUT_BATTERY_DIAGNOSTIC requires build-elecrow-battery-diagnostic; "
        "use tools/board-build.ps1 -Board elecrow -BatteryDiagnostic")
endif()
option(MORSESCOUT_ONLINE_ROOM
    "Build the Online Room spike: a Vail repeater client in Send Practice (never a release)" OFF)
set(MORSESCOUT_ONLINE_ROOM_URL "wss://vailmorse.com/chat?repeater=MorseScoutTest"
    CACHE STRING "Online Room spike: repeater URL including ?repeater=<room>")
set(MORSESCOUT_ONLINE_ROOM_LOOPBACK "1" CACHE STRING
    "Online Room spike: 1 plays the device's own echo (round-trip test), 0 does not")
if(MORSESCOUT_ONLINE_ROOM AND NOT BOARD_PROFILE STREQUAL "elecrow")
    message(FATAL_ERROR "MORSESCOUT_ONLINE_ROOM is Elecrow-only")
endif()
if(MORSESCOUT_ONLINE_ROOM AND NOT CMAKE_BINARY_DIR MATCHES "-online-room$")
    message(FATAL_ERROR
        "MORSESCOUT_ONLINE_ROOM requires build-elecrow-online-room; "
        "use tools/board-build.ps1 -Board elecrow -OnlineRoom")
endif()
if(MORSESCOUT_BATTERY_DIAGNOSTIC AND MORSESCOUT_POWER_TEST)
    message(FATAL_ERROR "Battery diagnostic and power test are separate test builds")
endif()

# Issue #97 controlled current A/B. Both variants execute the same Wi-Fi and
# ESP-Hosted shutdown; only the retained electrical level of C6_EN differs.
# PRODUCT is the normal firmware and is equivalent to the C6_OFF variant.
set(MORSESCOUT_C6_SLEEP_VARIANT "PRODUCT" CACHE STRING
    "Elecrow C6 deep-sleep diagnostic: PRODUCT, C6_ON, or C6_OFF")
set_property(CACHE MORSESCOUT_C6_SLEEP_VARIANT PROPERTY STRINGS PRODUCT C6_ON C6_OFF)
if(NOT MORSESCOUT_C6_SLEEP_VARIANT MATCHES "^(PRODUCT|C6_ON|C6_OFF)$")
    message(FATAL_ERROR
        "MORSESCOUT_C6_SLEEP_VARIANT must be PRODUCT, C6_ON, or C6_OFF")
endif()
if(NOT MORSESCOUT_C6_SLEEP_VARIANT STREQUAL "PRODUCT")
    if(NOT BOARD_PROFILE STREQUAL "elecrow")
        message(FATAL_ERROR "C6 sleep diagnostic variants are Elecrow-only")
    endif()
    if(MORSESCOUT_C6_SLEEP_VARIANT STREQUAL "C6_ON")
        set(_c6_sleep_variant_dir "on")
    else()
        set(_c6_sleep_variant_dir "off")
    endif()
    if(NOT CMAKE_BINARY_DIR MATCHES "-c6-${_c6_sleep_variant_dir}$")
        message(FATAL_ERROR
            "${MORSESCOUT_C6_SLEEP_VARIANT} requires build-elecrow-c6-${_c6_sleep_variant_dir}; "
            "use tools/board-build.ps1 -Board elecrow -C6SleepVariant On|Off")
    endif()
endif()

set(_board_sdkconfig_defaults
    "${CMAKE_CURRENT_SOURCE_DIR}/config/boards/sdkconfig.${BOARD_PROFILE}.defaults")
set(SDKCONFIG_DEFAULTS "${_board_sdkconfig_defaults}"
    CACHE STRING "Board-specific sdkconfig defaults" FORCE)
set(SDKCONFIG
    "${CMAKE_BINARY_DIR}/sdkconfig"
    CACHE FILEPATH "Build-directory-local sdkconfig" FORCE)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
if(MORSESCOUT_POWER_TEST)
    # Visible to every component: app_logic, ui and main compile their
    # guarded harness hooks only under this definition.
    idf_build_set_property(COMPILE_DEFINITIONS "MORSESCOUT_POWER_TEST=1" APPEND)
endif()
if(MORSESCOUT_BATTERY_DIAGNOSTIC)
    idf_build_set_property(COMPILE_DEFINITIONS
        "MORSESCOUT_BATTERY_DIAGNOSTIC=1" APPEND)
endif()
if(BOARD_PROFILE STREQUAL "elecrow")
    # Computer Link (ADR 0006): J16 high-speed USB as a composite HID keyboard
    # + MIDI device. Elecrow only; components/usb_link compiles to nothing
    # without this definition.
    idf_build_set_property(COMPILE_DEFINITIONS "MORSESCOUT_USB_LINK=1" APPEND)
endif()
if(MORSESCOUT_ONLINE_ROOM)
    idf_build_set_property(COMPILE_DEFINITIONS "MORSESCOUT_ONLINE_ROOM=1" APPEND)
    idf_build_set_property(COMPILE_DEFINITIONS
        "MORSESCOUT_ONLINE_ROOM_URL=\"${MORSESCOUT_ONLINE_ROOM_URL}\"" APPEND)
    idf_build_set_property(COMPILE_DEFINITIONS
        "MORSESCOUT_ONLINE_ROOM_LOOPBACK=${MORSESCOUT_ONLINE_ROOM_LOOPBACK}" APPEND)
endif()
if(MORSESCOUT_C6_SLEEP_VARIANT STREQUAL "C6_ON")
    idf_build_set_property(COMPILE_DEFINITIONS
        "MORSESCOUT_C6_SLEEP_DIAGNOSTIC_ON=1" APPEND)
elseif(MORSESCOUT_C6_SLEEP_VARIANT STREQUAL "C6_OFF")
    idf_build_set_property(COMPILE_DEFINITIONS
        "MORSESCOUT_C6_SLEEP_DIAGNOSTIC_OFF=1" APPEND)
endif()
project(morse_scout_${BOARD_PROFILE})

# ESP-Hosted 2.12.9 deinitializes the P4's entire shared SDMMC controller
# when releasing its slot-1 C6 transport. Apply the pinned compatibility fix
# after the component manager has materialized managed_components/.
include(cmake/patch_esp_hosted_shared_sdmmc.cmake)

if(BOARD_PROFILE STREQUAL "waveshare")
    if(NOT CONFIG_APP_BOARD_WAVESHARE OR CONFIG_APP_BOARD_ELECROW)
        message(FATAL_ERROR "WaveShare profile did not select only CONFIG_APP_BOARD_WAVESHARE")
    endif()
    if(NOT CONFIG_SECURE_FLASH_ENC_ENABLED)
        message(FATAL_ERROR "WaveShare requires flash encryption for the fused target board")
    endif()
    if(NOT CONFIG_NVS_ENCRYPTION)
        message(FATAL_ERROR "WaveShare requires NVS encryption for credential storage")
    endif()
elseif(BOARD_PROFILE STREQUAL "elecrow")
    if(NOT CONFIG_APP_BOARD_ELECROW OR CONFIG_APP_BOARD_WAVESHARE)
        message(FATAL_ERROR "Elecrow profile did not select only CONFIG_APP_BOARD_ELECROW")
    endif()
    if(CONFIG_SECURE_FLASH_ENC_ENABLED OR CONFIG_SECURE_BOOT OR CONFIG_NVS_ENCRYPTION)
        message(FATAL_ERROR
            "Elecrow development profile must remain plaintext and must not enable "
            "flash encryption, Secure Boot, or NVS encryption")
    endif()
    # sdkconfig defaults do not change an existing build directory's values.
    if(NOT CONFIG_TINYUSB_HID_COUNT EQUAL 1 OR NOT CONFIG_TINYUSB_MIDI_COUNT EQUAL 0)
        message(FATAL_ERROR
            "Computer Link needs CONFIG_TINYUSB_HID_COUNT=1 and CONFIG_TINYUSB_MIDI_COUNT=0 "
            "(config/boards/sdkconfig.elecrow.defaults); this build directory's sdkconfig "
            "predates them. Set both in ${SDKCONFIG} or rebuild the directory from its defaults.")
    endif()
endif()

# The BSP audio API accepts slot/clock configuration but no DMA geometry.
# Scope the default override to its library; keep managed sources untouched.
idf_component_get_property(WAVESHARE_BSP_LIB waveshare__esp32_p4_wifi6_touch_lcd_7b COMPONENT_LIB)
target_compile_options(${WAVESHARE_BSP_LIB} PRIVATE
    -include "${CMAKE_CURRENT_SOURCE_DIR}/components/board_support/bsp_audio_dma_config.h")

# Build a FAT image for the internal flash storage partition. Files under
# data/ are available on-device at /spiflash after board_mount_flashfs().
# ESP-IDF's fatfs_create_spiflash_image() helper always regenerates the image
# and FLASH_IN_PROJECT always adds it to normal app flashing. Track the data/
# files explicitly instead, and flash storage only via `idf.py storage-flash`.
set(STORAGE_BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/data")
set(STORAGE_STAGING_DIR "${CMAKE_BINARY_DIR}/storage-tree")
set(STORAGE_IMAGE "${CMAKE_BINARY_DIR}/storage.bin")
set(STORAGE_HARDWARE_OVERLAY
    "${CMAKE_CURRENT_SOURCE_DIR}/config/boards/device_config.${BOARD_PROFILE}.hardware.json")
set(STORAGE_PROFILE_ARGS)
set(STORAGE_PROFILE_DEPS)
if(EXISTS "${STORAGE_HARDWARE_OVERLAY}")
    list(APPEND STORAGE_PROFILE_ARGS --hardware-overlay "${STORAGE_HARDWARE_OVERLAY}")
    list(APPEND STORAGE_PROFILE_DEPS "${STORAGE_HARDWARE_OVERLAY}")
endif()
file(GLOB_RECURSE STORAGE_IMAGE_DEPS
     "${STORAGE_BASE_DIR}/*")

partition_table_get_partition_info(STORAGE_SIZE "--partition-name storage" "size")
partition_table_get_partition_info(STORAGE_OFFSET "--partition-name storage" "offset")

if("${STORAGE_SIZE}" AND "${STORAGE_OFFSET}")
    idf_build_get_property(IDF_PATH_VALUE IDF_PATH)
    idf_build_get_property(PYTHON_VALUE PYTHON)

    add_custom_command(
        OUTPUT "${STORAGE_IMAGE}"
        COMMAND "${PYTHON_VALUE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/prepare_storage_tree.py"
                --source "${STORAGE_BASE_DIR}"
                --output "${STORAGE_STAGING_DIR}"
                --profile "${BOARD_PROFILE}"
                ${STORAGE_PROFILE_ARGS}
        COMMAND "${PYTHON_VALUE}"
                "${IDF_PATH_VALUE}/components/fatfs/wl_fatfsgen.py"
                "${STORAGE_STAGING_DIR}"
                --long_name_support
                --partition_size "${STORAGE_SIZE}"
                --output_file "${STORAGE_IMAGE}"
                --sector_size 4096
        DEPENDS ${STORAGE_IMAGE_DEPS}
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/prepare_storage_tree.py"
                ${STORAGE_PROFILE_DEPS}
        COMMENT "Generating ${BOARD_PROFILE} storage.bin from staged data/"
        VERBATIM)

    add_custom_target(storage-bin DEPENDS "${STORAGE_IMAGE}")
    set_property(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" APPEND PROPERTY
                 ADDITIONAL_CLEAN_FILES "${STORAGE_IMAGE};${STORAGE_STAGING_DIR}")

    idf_component_get_property(main_args esptool_py FLASH_ARGS)
    idf_component_get_property(sub_args esptool_py FLASH_SUB_ARGS)
    esptool_py_flash_target(storage-flash "${main_args}" "${sub_args}" ALWAYS_PLAINTEXT)
    esptool_py_flash_to_partition(storage-flash "storage" "${STORAGE_IMAGE}")
    add_dependencies(storage-flash storage-bin)
else()
    add_custom_target(storage-bin
        COMMAND "${CMAKE_COMMAND}" -E false
        COMMENT "storage partition not found; cannot generate storage.bin")
endif()

# Package the immutable SanoTTS Heart W8/A32 voice independently of normal
# application flashes. Boards without the dedicated partition (WaveShare until
# Phase 6) still build the application and fail safely at runtime.
set(SANOTTS_HEART_DIR "${CMAKE_CURRENT_SOURCE_DIR}/sources/SanoTTS/heart-q8")
set(SANOTTS_IMAGE "${CMAKE_BINARY_DIR}/sanotts-heart-q8.bin")
partition_table_get_partition_info(SANOTTS_SIZE "--partition-name sanotts" "size")
if("${SANOTTS_SIZE}")
    idf_build_get_property(PYTHON_VALUE PYTHON)
    add_custom_command(
        OUTPUT "${SANOTTS_IMAGE}"
        COMMAND "${PYTHON_VALUE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/create_sanotts_heart_partition.py"
                "${SANOTTS_HEART_DIR}" "${SANOTTS_IMAGE}"
                --partition-size "${SANOTTS_SIZE}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/create_sanotts_heart_partition.py"
                "${SANOTTS_HEART_DIR}/front_q8.bin"
                "${SANOTTS_HEART_DIR}/model_q8.bin"
        COMMENT "Packaging SanoTTS Heart W8/A32 voice image"
        VERBATIM)
    add_custom_target(sanotts-bin DEPENDS "${SANOTTS_IMAGE}")
    idf_component_get_property(sanotts_main_args esptool_py FLASH_ARGS)
    idf_component_get_property(sanotts_sub_args esptool_py FLASH_SUB_ARGS)
    esptool_py_flash_target(sanotts-flash "${sanotts_main_args}"
                            "${sanotts_sub_args}" ALWAYS_PLAINTEXT)
    esptool_py_flash_to_partition(sanotts-flash "sanotts" "${SANOTTS_IMAGE}")
    add_dependencies(sanotts-flash sanotts-bin)
else()
    add_custom_target(sanotts-bin
        COMMAND "${CMAKE_COMMAND}" -E false
        COMMENT "sanotts partition not found; add the approved board partition before packaging voice data")
endif()
