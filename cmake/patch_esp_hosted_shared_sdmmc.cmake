# Compatibility correction for pinned espressif/esp_hosted 2.12.9.
# Remove this only after an adopted upstream release provides equivalent
# slot-specific teardown and shared-controller-aware initialization.

set(_hosted_sdio
    "${CMAKE_CURRENT_SOURCE_DIR}/managed_components/espressif__esp_hosted/host/port/esp/freertos/src/port_esp_hosted_host_sdio.c")
if(NOT EXISTS "${_hosted_sdio}")
    message(FATAL_ERROR "Pinned ESP-Hosted SDIO source not found: ${_hosted_sdio}")
endif()

file(READ "${_hosted_sdio}" _hosted_source)

set(_deinit_old "\tsdmmc_host_deinit();")
set(_deinit_new [=[	/* The P4 has one controller shared by both slots. Slot 0 may hold a
	 * mounted microSD card, so tearing down the whole controller here makes
	 * that live filesystem unusable. Release only ESP-Hosted's SDIO slot. */
	sdmmc_host_deinit_slot(context->config.slot);]=])

set(_init_old [=[	res = sdmmc_host_init();
	if (res != ESP_OK) {]=])
set(_init_new [=[	res = sdmmc_host_init();
	/* A mounted card on the other slot keeps the single P4 controller alive.
	 * IDF 6.0's legacy SDMMC shim reports that shared-controller case as
	 * NOT_FOUND (or INVALID_STATE on some revisions); slot initialization
	 * below remains required and is the ownership boundary for this client. */
	if (res != ESP_OK && res != ESP_ERR_NOT_FOUND && res != ESP_ERR_INVALID_STATE) {]=])

string(FIND "${_hosted_source}" "${_deinit_new}" _deinit_patched)
string(FIND "${_hosted_source}" "${_init_new}" _init_patched)
if(_deinit_patched GREATER_EQUAL 0 AND _init_patched GREATER_EQUAL 0)
    message(STATUS "ESP-Hosted shared-SDMMC compatibility fix already applied")
else()
    string(FIND "${_hosted_source}" "${_deinit_old}" _deinit_unpatched)
    string(FIND "${_hosted_source}" "${_init_old}" _init_unpatched)
    if(_deinit_unpatched LESS 0 OR _init_unpatched LESS 0)
        message(FATAL_ERROR
            "ESP-Hosted SDIO lifecycle source differs from pinned 2.12.9; "
            "review the shared-SDMMC compatibility fix before building")
    endif()
    string(REPLACE "${_deinit_old}" "${_deinit_new}"
           _hosted_source "${_hosted_source}")
    string(REPLACE "${_init_old}" "${_init_new}"
           _hosted_source "${_hosted_source}")
    file(WRITE "${_hosted_sdio}" "${_hosted_source}")
    message(STATUS "Applied ESP-Hosted shared-SDMMC compatibility fix")
endif()

unset(_hosted_source)
unset(_hosted_sdio)
