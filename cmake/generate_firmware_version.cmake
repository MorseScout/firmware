if(NOT DEFINED VERSION_FILE OR NOT DEFINED HEADER_FILE OR NOT DEFINED BOARD_PROFILE)
    message(FATAL_ERROR "VERSION_FILE, HEADER_FILE, and BOARD_PROFILE are required")
endif()
if(NOT EXISTS "${VERSION_FILE}")
    message(FATAL_ERROR "Firmware version file does not exist: ${VERSION_FILE}")
endif()

file(READ "${VERSION_FILE}" firmware_version)
string(STRIP "${firmware_version}" firmware_version)
if(firmware_version STREQUAL "")
    message(FATAL_ERROR "Firmware version file is empty: ${VERSION_FILE}")
endif()

# Normalize version files written by firmware releases before the unified
# Elecrow suffix and spelled-out month format were introduced.
string(REGEX REPLACE "-Elecrow_HW_V1\\.1$" "-Elecrow" firmware_version "${firmware_version}")
if(firmware_version MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)(-Build-.*)$")
    set(version_year "${CMAKE_MATCH_1}")
    set(version_month "${CMAKE_MATCH_2}")
    set(version_day "${CMAKE_MATCH_3}")
    set(version_tail "${CMAKE_MATCH_4}")
    set(month_names JAN FEB MAR APR MAY JUN JUL AUG SEP OCT NOV DEC)
    math(EXPR version_month_index "${version_month} - 1")
    list(GET month_names ${version_month_index} version_month_name)
    set(firmware_version
        "${version_year}-${version_month_name}-${version_day}${version_tail}")
endif()

if(BOARD_PROFILE STREQUAL "elecrow")
    set(board_suffix "Elecrow")
elseif(BOARD_PROFILE STREQUAL "waveshare")
    set(board_suffix "WaveShare")
else()
    message(FATAL_ERROR "Unsupported BOARD_PROFILE: ${BOARD_PROFILE}")
endif()

if(firmware_version MATCHES "-Elecrow$" OR firmware_version MATCHES "-WaveShare$")
    set(firmware_display_version "${firmware_version}")
else()
    set(firmware_display_version "${firmware_version}-${board_suffix}")
endif()

get_filename_component(header_directory "${HEADER_FILE}" DIRECTORY)
file(MAKE_DIRECTORY "${header_directory}")
set(header_content
    "#pragma once\n\n#define FIRMWARE_DISPLAY_VERSION \"${firmware_display_version}\"\n")

# Avoid touching the generated header when its content is unchanged so an
# incremental build remains incremental for both board build directories.
if(EXISTS "${HEADER_FILE}")
    file(READ "${HEADER_FILE}" previous_content)
endif()
if(NOT previous_content STREQUAL header_content)
    file(WRITE "${HEADER_FILE}" "${header_content}")
endif()
