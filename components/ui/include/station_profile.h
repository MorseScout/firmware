/**
 * @file station_profile.h
 * @brief Operator station details: field rules shared by the UI and storage.
 *
 * Settings -> Personalization (issue #82) stores the operator's Callsign,
 * Name, City and State. This module is the single owner of the field rules:
 * the screen filters typed text and validates fields with it, and the
 * settings store normalizes what it loads from NVS with it, so a value that
 * the screen would refuse can never come back from storage as raw text.
 *
 * Pure C: no LVGL, ESP-IDF or FreeRTOS dependencies, so it is host-tested
 * (tests/test_station_profile.py).
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    STATION_CALLSIGN_MIN_LEN = 3,
    STATION_CALLSIGN_MAX_LEN = 12,
    STATION_NAME_MAX_LEN = 10,
    STATION_CITY_MAX_LEN = 24,
    STATION_STATE_MAX_LEN = 6,
};

typedef enum {
    STATION_FIELD_CALLSIGN = 0,
    STATION_FIELD_NAME,
    STATION_FIELD_CITY,
    STATION_FIELD_STATE,
    STATION_FIELD_COUNT,
} station_field_t;

/*
 * Size for a buffer that receives station_field_normalize() output of any
 * field: the longest field (City), one extra character so an over-long value
 * is detected rather than silently truncated, and the terminator.
 */
#define STATION_NORMALIZE_BUFFER_SIZE (STATION_CITY_MAX_LEN + 2)

/** Station details. Every field is uppercase and either valid or empty. */
typedef struct {
    char callsign[STATION_CALLSIGN_MAX_LEN + 1];
    char name[STATION_NAME_MAX_LEN + 1];
    char city[STATION_CITY_MAX_LEN + 1];
    char state[STATION_STATE_MAX_LEN + 1];
} station_profile_t;

/**
 * Normalize one field value and report whether it is valid.
 *
 * Normalization uppercases letters and, for City, trims and collapses runs of
 * spaces. @p out receives the normalized text, truncated to @p out_size, even
 * when the value is invalid. An empty value is never valid.
 */
bool station_field_normalize(station_field_t field, const char *text,
                             char *out, size_t out_size);

/* Editing key codes that LVGL sends through LV_EVENT_INSERT (LV_KEY_BACKSPACE, LV_KEY_DEL). */
#define STATION_KEY_BACKSPACE '\x08'
#define STATION_KEY_DELETE '\x7f'

/**
 * Keep only the characters the field accepts, uppercased, up to its maximum
 * length. Used for text typed on the keyboard. The Backspace and Delete key
 * codes pass through unchanged so deletion keeps working.
 */
void station_field_filter(station_field_t field, const char *text,
                          char *out, size_t out_size);

/**
 * The storage of one field inside @p profile, and its size including the
 * terminator in @p size. Returns NULL (size 0) for an unknown field.
 */
char *station_profile_field(station_profile_t *profile, station_field_t field,
                            size_t *size);

/** Normalize every field in place; an invalid field becomes empty. */
void station_profile_normalize(station_profile_t *profile);

/** True when all four fields hold valid values (the Save rule). */
bool station_profile_is_complete(const station_profile_t *profile);

/**
 * Compose the QTH "CITY, STATE". Returns its length, or 0 (and an empty
 * @p out) when City or State is empty or the buffer is too small.
 */
size_t station_profile_format_qth(const station_profile_t *profile,
                                  char *out, size_t out_size);

/**
 * Reads the stored string for @p key into @p out. Returns false when the key
 * is missing, unreadable or does not fit.
 */
typedef bool (*station_profile_reader_t)(void *ctx, const char *key,
                                         char *out, size_t out_size);

/**
 * Load a profile through @p reader using the storage keys "callsign", "name",
 * "city" and "state". A missing, unreadable or invalid value loads as empty.
 */
void station_profile_load(station_profile_t *profile,
                          station_profile_reader_t reader, void *ctx);

/** Storage key of a field ("callsign", "name", "city" or "state"). */
const char *station_field_key(station_field_t field);

/**
 * The uppercase characters a field accepts, for lv_textarea_set_accepted_chars().
 * Lowercase input is uppercased by station_field_filter() before LVGL checks it.
 */
const char *station_field_accepted_chars(station_field_t field);

/** Maximum length of a field, excluding the terminator. */
size_t station_field_max_len(station_field_t field);

#ifdef __cplusplus
}
#endif
