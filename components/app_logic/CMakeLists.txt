idf_component_register(
    SRCS            "activity_worker.c"
                    "app_router.c"
                    "app_tasks.c"
                    "app_morse.c"
                    "app_callsigns.c"
                    "app_callsign_selection.c"
                    "app_adv_presets.c"
                    "app_sidetone_presets.c"
                    "app_settings.c"
                    "backlight_policy.c"
                    "backlight_rules.c"
                    "app_settings_ui.c"
                    "app_startup.c"
                    "computer_link.c"
                    "app_volume_calibration.c"
                    "battery_estimator.c"
                    "c6_ota.c"
                    "c6_firmware.c"
                    "c6_update.c"
                    "cw_abbreviations.c"
                    "encoder_input.c"
                    "fist_check.c"
                    "flashcard_game.c"
                    "koch_game.c"
                    "mixer_load_test.c"
                    "morse_audio.c"
                    "morse_mixer.c"
                    "morse_qsb.c"
                    "morse_qrn.c"
                    "morse_qrm.c"
                    "morse_input.c"
                    "qso_call_areas.c"
                    "qso_callsign.c"
                    "qso_engine.c"
                    "qso_phrasing.c"
                    "qso_game.c"
                    "receive_letters.c"
                    "receive_book.c"
                    "receive_book_chunker.c"
                    "receive_words.c"
                    "send_game.c"
                    "sender_profile.c"
                    "send_practice.c"
                    "time_sync.c"
                    "tts_test.c"
                    "ui_resume.c"
                    "wifi_credentials.c"
                    "wifi_identity_store.c"
                    "wifi_pkcs12_import.c"
                    "wifi_cert_probe.c"
                    "wifi_manager.c"

    EMBED_FILES     "startup_melody.pcm"
    INCLUDE_DIRS    "include"
    REQUIRES        board_support ui driver nvs_flash esp_event esp_netif esp_wifi diagnostic_service system_config
    PRIV_REQUIRES   usb_link esp_timer esp_hw_support esp_app_format espressif__esp_hosted espressif__cjson sanotts_engine wpa_supplicant mbedtls wolfssl
)

# Keep the recovery image inside the P4 application: WebFlasher and P4 OTA
# deliver the exact same C6 payload without a separate SD-card step.
if(CONFIG_APP_BOARD_ELECROW)
    # Build directories configured before slave_firmware/ was renamed to
    # c6_firmware/ cache the old paths; drop them so the defaults below apply.
    foreach(_c6_cached C6_IMAGE C6_VERSION)
        if(DEFINED CACHE{${_c6_cached}} AND "$CACHE{${_c6_cached}}" MATCHES "/slave_firmware/")
            unset(${_c6_cached} CACHE)
        endif()
    endforeach()
    set(C6_IMAGE "${PROJECT_DIR}/c6_firmware/c6_hosted.bin" CACHE FILEPATH "C6 image bundled with P4")
    set(C6_VERSION "${PROJECT_DIR}/c6_firmware/version.txt" CACHE FILEPATH "Required C6 version file")
    set(C6_GENERATOR "${PROJECT_DIR}/tools/c6_bundle.py")
    set(C6_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/c6_bundle_manifest.h")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${C6_IMAGE}" "${C6_VERSION}" "${C6_GENERATOR}")
    execute_process(COMMAND "${PYTHON}" "${C6_GENERATOR}"
        "${C6_IMAGE}" "${C6_VERSION}" "${C6_MANIFEST}"
        RESULT_VARIABLE C6_RESULT OUTPUT_VARIABLE C6_METADATA ERROR_VARIABLE C6_ERROR)
    if(NOT C6_RESULT EQUAL 0)
        message(FATAL_ERROR "Invalid C6 bundle. Run c6_firmware/build_c6_firmware.ps1. ${C6_ERROR}")
    endif()
    message(STATUS "C6 bundle: ${C6_METADATA}")
    target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_add_binary_data(${COMPONENT_LIB} "${C6_IMAGE}" BINARY RENAME_TO c6_payload)
    # Retain the recovery payload even before any update is requested. Linker
    # section garbage collection must not discard an unused recovery image.
    target_link_options(${COMPONENT_LIB} INTERFACE
        "-Wl,--undefined=_binary_c6_payload_start")
endif()

if(MORSESCOUT_POWER_TEST)
    # Battery-calibration power test harness; absent from normal builds.
    target_sources(${COMPONENT_LIB} PRIVATE "power_test.c" "power_test_plan.c")
endif()

if(MORSESCOUT_BATTERY_DIAGNOSTIC)
    target_sources(${COMPONENT_LIB} PRIVATE "battery_diagnostic.c")
endif()

if(MORSESCOUT_C6_UPDATE_TEST_CONTROLS)
    target_sources(${COMPONENT_LIB} PRIVATE "c6_update_test.c")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE MORSESCOUT_C6_UPDATE_TEST_CONTROLS=1)
endif()
