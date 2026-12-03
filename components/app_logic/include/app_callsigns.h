#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APP_CALLSIGN_TEXT_LEN             12U
#define APP_CALLSIGN_COUNTRY_TEXT_LEN     64U
#define APP_CALLSIGN_PREFIX_TEXT_LEN      6U

typedef enum {
    APP_CALLSIGN_SOURCE_US = 0,
    APP_CALLSIGN_SOURCE_CANADA,
    APP_CALLSIGN_SOURCE_INTERNATIONAL,
} app_callsign_source_t;

typedef struct {
    bool include_us;
    bool include_canada;
    bool include_international;
    uint8_t us_weight;
    uint8_t canada_weight;
    uint8_t international_weight;
} app_callsign_options_t;

typedef struct {
    char text[APP_CALLSIGN_TEXT_LEN];
    char country[APP_CALLSIGN_COUNTRY_TEXT_LEN];
    char prefix[APP_CALLSIGN_PREFIX_TEXT_LEN];
    app_callsign_source_t source;
    uint8_t numeral;
    uint8_t suffix_len;
} app_callsign_t;

esp_err_t app_callsigns_init(void);

esp_err_t app_callsigns_generate_us(app_callsign_t *out);
esp_err_t app_callsigns_generate_canadian(app_callsign_t *out);
esp_err_t app_callsigns_generate_international(app_callsign_t *out);

// Select an origin from a caller-controlled value in the inclusive range
// 0..99. All-zero weights request the legacy defaults (80/15/5 when all
// origins are enabled). Otherwise weights must total 100, enabled origins
// must have nonzero weights, and disabled origins must have zero weight.
esp_err_t app_callsigns_select_source(const app_callsign_options_t *options,
                                      uint8_t random_value,
                                      app_callsign_source_t *out_source);
esp_err_t app_callsigns_generate(const app_callsign_options_t *options,
                                 app_callsign_t *out);

size_t app_callsigns_international_rule_count(void);
const char *app_callsigns_international_source(void);
const char *app_callsign_source_name(app_callsign_source_t source);

#ifdef __cplusplus
}
#endif
