#include "app_callsigns.h"

static esp_err_t select_legacy_default(bool us,
                                       bool canada,
                                       bool international,
                                       uint8_t pick,
                                       app_callsign_source_t *out_source)
{
    if (!us && !canada && !international) {
        us = true;
        canada = true;
        international = true;
    }

    if (us && !canada && !international) {
        *out_source = APP_CALLSIGN_SOURCE_US;
    } else if (!us && canada && !international) {
        *out_source = APP_CALLSIGN_SOURCE_CANADA;
    } else if (!us && !canada && international) {
        *out_source = APP_CALLSIGN_SOURCE_INTERNATIONAL;
    } else if (us && canada && international) {
        *out_source = pick < 80U ? APP_CALLSIGN_SOURCE_US :
                      pick < 95U ? APP_CALLSIGN_SOURCE_CANADA :
                                   APP_CALLSIGN_SOURCE_INTERNATIONAL;
    } else if (us && canada) {
        *out_source = pick < 80U ? APP_CALLSIGN_SOURCE_US :
                                   APP_CALLSIGN_SOURCE_CANADA;
    } else if (us && international) {
        *out_source = pick < 90U ? APP_CALLSIGN_SOURCE_US :
                                   APP_CALLSIGN_SOURCE_INTERNATIONAL;
    } else {
        *out_source = pick < 90U ? APP_CALLSIGN_SOURCE_CANADA :
                                   APP_CALLSIGN_SOURCE_INTERNATIONAL;
    }

    return ESP_OK;
}

esp_err_t app_callsigns_select_source(const app_callsign_options_t *options,
                                      uint8_t random_value,
                                      app_callsign_source_t *out_source)
{
    if (out_source == NULL || random_value >= 100U) {
        return ESP_ERR_INVALID_ARG;
    }

    bool us = true;
    bool canada = true;
    bool international = true;
    uint8_t us_weight = 0U;
    uint8_t canada_weight = 0U;
    uint8_t international_weight = 0U;

    if (options != NULL) {
        us = options->include_us;
        canada = options->include_canada;
        international = options->include_international;
        us_weight = options->us_weight;
        canada_weight = options->canada_weight;
        international_weight = options->international_weight;
    }

    if (us_weight == 0U && canada_weight == 0U && international_weight == 0U) {
        return select_legacy_default(us, canada, international,
                                     random_value, out_source);
    }

    uint16_t total = (uint16_t)us_weight + canada_weight + international_weight;
    if (total != 100U ||
        us != (us_weight > 0U) ||
        canada != (canada_weight > 0U) ||
        international != (international_weight > 0U)) {
        return ESP_ERR_INVALID_ARG;
    }

    if (random_value < us_weight) {
        *out_source = APP_CALLSIGN_SOURCE_US;
    } else if (random_value < (uint16_t)us_weight + canada_weight) {
        *out_source = APP_CALLSIGN_SOURCE_CANADA;
    } else {
        *out_source = APP_CALLSIGN_SOURCE_INTERNATIONAL;
    }
    return ESP_OK;
}
