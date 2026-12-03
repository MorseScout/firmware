#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    APP_SIDETONE_MAX_PRESETS = 16,
    APP_SIDETONE_MAX_HARMONICS = 8,
};

typedef struct {
    uint8_t multiple;
    int16_t gain_permille;
    int16_t phase_degrees;
} app_sidetone_harmonic_t;

typedef struct {
    uint16_t dit_attack_ms;
    uint16_t dit_decay_ms;
    uint16_t dah_attack_ms;
    uint16_t dah_decay_ms;
} app_sidetone_envelope_t;

typedef struct {
    bool enabled;
    int16_t amplitude;
} app_sidetone_keepalive_t;

typedef struct {
    uint8_t lowpass_shift;
    uint8_t stages;
    bool soft_limit;
    int16_t asymmetry_permille;
} app_sidetone_filter_t;

typedef struct {
    bool enabled;
    uint16_t frequency_hz;
    uint16_t depth_permille;
    uint16_t second_depth_permille;
    uint16_t glide_ms;
    uint16_t glide_permille;
    uint16_t transient_ms;
    uint16_t transient_gain_permille;
} app_sidetone_modulation_t;

typedef struct {
    char id[24];
    char name[32];
    char description[48];
    uint16_t frequency_hz;
    uint16_t volume_permille;
    app_sidetone_envelope_t envelope;
    app_sidetone_keepalive_t keepalive;
    app_sidetone_filter_t filter;
    app_sidetone_modulation_t modulation;
    uint8_t harmonic_count;
    app_sidetone_harmonic_t harmonics[APP_SIDETONE_MAX_HARMONICS];
} app_sidetone_preset_t;

esp_err_t app_sidetone_presets_init(void);
size_t app_sidetone_preset_count(void);
const app_sidetone_preset_t *app_sidetone_preset_get(size_t index);
int app_sidetone_preset_find_id(const char *id);
const char *app_sidetone_preset_name(size_t index);
uint16_t app_sidetone_preset_frequency(size_t index);
void app_sidetone_build_options(char *buffer, size_t buffer_size);
const char *app_sidetone_preset_source(void);

#ifdef __cplusplus
}
#endif
