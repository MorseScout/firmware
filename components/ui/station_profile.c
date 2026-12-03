#include "station_profile.h"

#include <string.h>

static char to_upper_ascii(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

static bool is_letter(char c)
{
    return c >= 'A' && c <= 'Z';
}

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool field_accepts(station_field_t field, char c)
{
    return c != '\0' && strchr(station_field_accepted_chars(field), c) != NULL;
}

static size_t field_min_len(station_field_t field)
{
    return field == STATION_FIELD_CALLSIGN ? STATION_CALLSIGN_MIN_LEN : 1U;
}

bool station_field_normalize(station_field_t field, const char *text,
                             char *out, size_t out_size)
{
    if (out == NULL || out_size == 0U) {
        return false;
    }
    out[0] = '\0';
    if (text == NULL || field >= STATION_FIELD_COUNT) {
        return false;
    }

    size_t len = 0U;
    bool accepted = true;
    bool has_letter = false;
    bool has_digit = false;
    bool collapse_spaces = field == STATION_FIELD_CITY;
    char prev = '\0';
    for (const char *p = text; *p != '\0'; p++) {
        char c = to_upper_ascii(*p);
        if (!field_accepts(field, c)) {
            accepted = false;
        }
        if (collapse_spaces && c == ' ') {
            // Drop leading spaces and every space that follows another one;
            // a trailing space is removed after the loop.
            if (len == 0U || prev == ' ') {
                continue;
            }
        }
        prev = c;
        has_letter = has_letter || is_letter(c);
        has_digit = has_digit || is_digit(c);
        if (len + 1U < out_size) {
            out[len] = c;
        }
        len++;
    }
    if (collapse_spaces && prev == ' ') {
        len--;
    }
    out[len < out_size ? len : out_size - 1U] = '\0';

    if (!accepted || len < field_min_len(field) ||
        len > station_field_max_len(field)) {
        return false;
    }
    if (field == STATION_FIELD_CALLSIGN && !(has_letter && has_digit)) {
        return false;
    }
    return len + 1U <= out_size;
}

void station_field_filter(station_field_t field, const char *text,
                          char *out, size_t out_size)
{
    if (out == NULL || out_size == 0U) {
        return;
    }
    size_t limit = station_field_max_len(field);
    if (limit > out_size - 1U) {
        limit = out_size - 1U;
    }
    size_t len = 0U;
    for (const char *p = text; p != NULL && *p != '\0' && len < limit; p++) {
        char c = to_upper_ascii(*p);
        // Editing keys are not text: LVGL announces Backspace/Delete as an
        // insert of 0x08/0x7F, and dropping them would block deletion.
        if (field_accepts(field, c) || c == STATION_KEY_BACKSPACE || c == STATION_KEY_DELETE) {
            out[len++] = c;
        }
    }
    out[len] = '\0';
}

char *station_profile_field(station_profile_t *profile, station_field_t field,
                            size_t *size)
{
    size_t unused = 0U;
    size_t *out_size = size != NULL ? size : &unused;
    if (profile == NULL) {
        *out_size = 0U;
        return NULL;
    }
    switch (field) {
    case STATION_FIELD_CALLSIGN:
        *out_size = sizeof(profile->callsign);
        return profile->callsign;
    case STATION_FIELD_NAME:
        *out_size = sizeof(profile->name);
        return profile->name;
    case STATION_FIELD_CITY:
        *out_size = sizeof(profile->city);
        return profile->city;
    case STATION_FIELD_STATE:
        *out_size = sizeof(profile->state);
        return profile->state;
    default:
        *out_size = 0U;
        return NULL;
    }
}

static void normalize_into(station_field_t field, const char *raw,
                           char *dst, size_t dst_size)
{
    // Room for an over-long raw value, so validity never depends on dst.
    char scratch[STATION_NORMALIZE_BUFFER_SIZE];
    if (!station_field_normalize(field, raw, scratch, sizeof(scratch)) ||
        strlen(scratch) + 1U > dst_size) {
        scratch[0] = '\0';
    }
    memcpy(dst, scratch, strlen(scratch) + 1U);
}

void station_profile_normalize(station_profile_t *profile)
{
    if (profile == NULL) {
        return;
    }
    for (int f = 0; f < STATION_FIELD_COUNT; f++) {
        size_t size = 0U;
        char *value = station_profile_field(profile, (station_field_t)f, &size);
        value[size - 1U] = '\0';
        char raw[STATION_CITY_MAX_LEN + 1U];
        memcpy(raw, value, size);
        normalize_into((station_field_t)f, raw, value, size);
    }
}

bool station_profile_is_complete(const station_profile_t *profile)
{
    if (profile == NULL) {
        return false;
    }
    station_profile_t copy = *profile;
    for (int f = 0; f < STATION_FIELD_COUNT; f++) {
        size_t size = 0U;
        const char *value = station_profile_field(&copy, (station_field_t)f, &size);
        char normalized[STATION_NORMALIZE_BUFFER_SIZE];
        if (memchr(value, '\0', size) == NULL ||
            !station_field_normalize((station_field_t)f, value, normalized,
                                     sizeof(normalized)) ||
            strcmp(normalized, value) != 0) {
            return false;
        }
    }
    return true;
}

size_t station_profile_format_qth(const station_profile_t *profile,
                                  char *out, size_t out_size)
{
    if (out == NULL || out_size == 0U) {
        return 0U;
    }
    out[0] = '\0';
    if (profile == NULL || profile->city[0] == '\0' || profile->state[0] == '\0') {
        return 0U;
    }
    size_t city_len = strnlen(profile->city, sizeof(profile->city));
    size_t state_len = strnlen(profile->state, sizeof(profile->state));
    size_t len = city_len + 2U + state_len;
    if (len + 1U > out_size) {
        return 0U;
    }
    memcpy(out, profile->city, city_len);
    memcpy(out + city_len, ", ", 2U);
    memcpy(out + city_len + 2U, profile->state, state_len);
    out[len] = '\0';
    return len;
}

void station_profile_load(station_profile_t *profile,
                          station_profile_reader_t reader, void *ctx)
{
    if (profile == NULL) {
        return;
    }
    memset(profile, 0, sizeof(*profile));
    if (reader == NULL) {
        return;
    }
    for (int f = 0; f < STATION_FIELD_COUNT; f++) {
        station_field_t field = (station_field_t)f;
        // Larger than any valid field, so a stored City with extra spaces
        // still normalizes; anything longer fails the read and stays empty.
        char raw[48];
        if (!reader(ctx, station_field_key(field), raw, sizeof(raw))) {
            continue;
        }
        raw[sizeof(raw) - 1U] = '\0';
        size_t size = 0U;
        char *value = station_profile_field(profile, field, &size);
        normalize_into(field, raw, value, size);
    }
}

const char *station_field_key(station_field_t field)
{
    switch (field) {
    case STATION_FIELD_CALLSIGN: return "callsign";
    case STATION_FIELD_NAME: return "name";
    case STATION_FIELD_CITY: return "city";
    case STATION_FIELD_STATE: return "state";
    default: return "";
    }
}

#define STATION_LETTERS "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
#define STATION_DIGITS "0123456789"

const char *station_field_accepted_chars(station_field_t field)
{
    // Every character here exists in Morse, so coaching can send any value.
    switch (field) {
    case STATION_FIELD_CALLSIGN: return STATION_LETTERS STATION_DIGITS "/";
    case STATION_FIELD_NAME: return STATION_LETTERS;
    case STATION_FIELD_CITY: return STATION_LETTERS STATION_DIGITS " .-";
    case STATION_FIELD_STATE: return STATION_LETTERS STATION_DIGITS;
    default: return "";
    }
}

size_t station_field_max_len(station_field_t field)
{
    switch (field) {
    case STATION_FIELD_CALLSIGN: return STATION_CALLSIGN_MAX_LEN;
    case STATION_FIELD_NAME: return STATION_NAME_MAX_LEN;
    case STATION_FIELD_CITY: return STATION_CITY_MAX_LEN;
    case STATION_FIELD_STATE: return STATION_STATE_MAX_LEN;
    default: return 0U;
    }
}
