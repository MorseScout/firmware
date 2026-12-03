if(NOT DEFINED VERSION_FILE OR NOT DEFINED HEADER_FILE OR
   NOT DEFINED FINGERPRINT_FILE OR NOT DEFINED SOURCE_DIR OR
   NOT DEFINED BOARD_PROFILE)
    message(FATAL_ERROR
        "VERSION_FILE, HEADER_FILE, FINGERPRINT_FILE, SOURCE_DIR, and BOARD_PROFILE are required")
endif()

# Check on every build, but advance only when a firmware input changed.
set(version_lock_file "${VERSION_FILE}.lock")
file(LOCK "${version_lock_file}" GUARD PROCESS TIMEOUT 30
     RESULT_VARIABLE lock_result)
if(NOT lock_result EQUAL 0)
    message(FATAL_ERROR "Cannot lock firmware version file: ${lock_result}")
endif()

execute_process(
    COMMAND git -C "${SOURCE_DIR}" ls-files --cached --others --exclude-standard
    RESULT_VARIABLE git_result
    OUTPUT_VARIABLE repository_files
    OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT git_result EQUAL 0)
    message(FATAL_ERROR "Cannot enumerate firmware inputs with git")
endif()
string(REPLACE "\r\n" "\n" repository_files "${repository_files}")
string(REPLACE "\n" ";" repository_files "${repository_files}")

# Hash source, generated UI, configuration, bundled components, and build
# logic. Documentation, tests, build outputs, and separately-flashed storage
# data do not affect the application binary and are intentionally excluded.
# The build number identifies one repository firmware state across supported
# boards. Board-specific files are already part of the hash, while the board
# name itself belongs only in the displayed version suffix.
set(source_fingerprint "firmware-inputs-v1")
foreach(relative_path IN LISTS repository_files)
    if(relative_path MATCHES "^(CMakeLists\\.txt|dependencies\\.lock|partitions\\.csv|sdkconfig\\.defaults|cmake/|components/|config/|main/|managed_components/|c6_firmware/|third_party/)")
        set(input_file "${SOURCE_DIR}/${relative_path}")
        if(EXISTS "${input_file}" AND NOT IS_DIRECTORY "${input_file}")
            file(SHA256 "${input_file}" input_hash)
            string(SHA256 source_fingerprint
                "${source_fingerprint}\n${relative_path}:${input_hash}")
        endif()
    endif()
endforeach()

if(EXISTS "${VERSION_FILE}")
    file(READ "${VERSION_FILE}" previous_version)
    string(STRIP "${previous_version}" previous_version)
endif()
if(EXISTS "${FINGERPRINT_FILE}")
    file(READ "${FINGERPRINT_FILE}" previous_fingerprint)
    string(STRIP "${previous_fingerprint}" previous_fingerprint)
endif()

set(build_number 0)
if(previous_version MATCHES "^([0-9]+-[A-Z][A-Z][A-Z]-[0-9]+)-Build-([0-9]+)")
    set(build_date "${CMAKE_MATCH_1}")
    set(build_number "${CMAKE_MATCH_2}")
elseif(previous_version MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)-Build-([0-9]+)")
    set(legacy_year "${CMAKE_MATCH_1}")
    set(legacy_month "${CMAKE_MATCH_2}")
    set(legacy_day "${CMAKE_MATCH_3}")
    set(build_number "${CMAKE_MATCH_4}")
    set(month_names JAN FEB MAR APR MAY JUN JUL AUG SEP OCT NOV DEC)
    math(EXPR legacy_month_index "${legacy_month} - 1")
    list(GET month_names ${legacy_month_index} legacy_month_name)
    set(build_date "${legacy_year}-${legacy_month_name}-${legacy_day}")
endif()
if(DEFINED build_number)
    string(REGEX REPLACE "^0+" "" build_number "${build_number}")
    if(build_number STREQUAL "")
        set(build_number 0)
    endif()
endif()

if(NOT "${previous_fingerprint}" STREQUAL "${source_fingerprint}")
    math(EXPR build_number "${build_number} + 1")
    string(TIMESTAMP build_year "%Y")
    string(TIMESTAMP build_month "%m")
    string(TIMESTAMP build_day "%d")
    set(month_names JAN FEB MAR APR MAY JUN JUL AUG SEP OCT NOV DEC)
    math(EXPR build_month_index "${build_month} - 1")
    list(GET month_names ${build_month_index} build_month_name)
    set(build_date "${build_year}-${build_month_name}-${build_day}")
    set(version_changed TRUE)
else()
    set(version_changed FALSE)
endif()

if(build_number LESS 10)
    set(build_number_padded "000${build_number}")
elseif(build_number LESS 100)
    set(build_number_padded "00${build_number}")
elseif(build_number LESS 1000)
    set(build_number_padded "0${build_number}")
else()
    set(build_number_padded "${build_number}")
endif()
set(firmware_version "${build_date}-Build-${build_number_padded}")

if(BOARD_PROFILE STREQUAL "elecrow")
    set(board_suffix "Elecrow")
elseif(BOARD_PROFILE STREQUAL "waveshare")
    set(board_suffix "WaveShare")
else()
    message(FATAL_ERROR "Unsupported BOARD_PROFILE: ${BOARD_PROFILE}")
endif()
set(firmware_display_version "${firmware_version}-${board_suffix}")
set(header_content
    "#pragma once\n\n#define FIRMWARE_DISPLAY_VERSION \"${firmware_display_version}\"\n")

get_filename_component(header_directory "${HEADER_FILE}" DIRECTORY)
file(MAKE_DIRECTORY "${header_directory}")

if(version_changed)
    file(WRITE "${VERSION_FILE}" "${firmware_display_version}\n")
    file(WRITE "${FINGERPRINT_FILE}" "${source_fingerprint}\n")
    message(STATUS "Firmware inputs changed; advanced version to ${firmware_display_version}")
else()
    message(STATUS "Firmware inputs unchanged; retaining ${firmware_display_version}")
endif()

# Preserve the header timestamp when its content is unchanged so Ninja keeps
# the existing application binary untouched.
set(temporary_header "${HEADER_FILE}.tmp")
file(WRITE "${temporary_header}" "${header_content}")
file(SHA256 "${temporary_header}" new_header_hash)
if(EXISTS "${HEADER_FILE}")
    file(SHA256 "${HEADER_FILE}" old_header_hash)
endif()
if(NOT "${old_header_hash}" STREQUAL "${new_header_hash}")
    file(RENAME "${temporary_header}" "${HEADER_FILE}")
else()
    file(REMOVE "${temporary_header}")
endif()
file(REMOVE "${temporary_header}")
