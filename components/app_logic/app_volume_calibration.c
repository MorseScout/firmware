#include "app_volume_calibration.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "nvs.h"
#include <stdatomic.h>
#include <stddef.h>

static const char *TAG = "volume_cal";

enum {
    VOLUME_CAL_MAGIC = 0x504f5443U, // "POTC"
    VOLUME_CAL_VERSION = 1,
    VOLUME_CAL_RAW_MIN = 0,
    VOLUME_CAL_RAW_MAX = 4095,
    VOLUME_CAL_MIN_SPAN = 256,
};

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    int32_t minimum_raw;
    int32_t maximum_raw;
    uint32_t crc32;
} volume_cal_record_t;

static atomic_bool s_valid;
static atomic_int s_minimum_raw;
static atomic_int s_maximum_raw;

static bool endpoints_valid(int32_t minimum_raw, int32_t maximum_raw)
{
    int32_t span = maximum_raw - minimum_raw;
    if (span < 0) span = -span;
    return minimum_raw >= VOLUME_CAL_RAW_MIN && minimum_raw <= VOLUME_CAL_RAW_MAX &&
           maximum_raw >= VOLUME_CAL_RAW_MIN && maximum_raw <= VOLUME_CAL_RAW_MAX &&
           span >= VOLUME_CAL_MIN_SPAN;
}

static uint32_t record_crc(const volume_cal_record_t *record)
{
    return esp_rom_crc32_le(0, (const uint8_t *)record,
                            offsetof(volume_cal_record_t, crc32));
}

static bool record_valid(const volume_cal_record_t *record)
{
    return record->magic == VOLUME_CAL_MAGIC &&
           record->version == VOLUME_CAL_VERSION &&
           record->size == sizeof(*record) &&
           endpoints_valid(record->minimum_raw, record->maximum_raw) &&
           record->crc32 == record_crc(record);
}

static void publish(const volume_cal_record_t *record)
{
    atomic_store_explicit(&s_minimum_raw, record->minimum_raw,
                          memory_order_relaxed);
    atomic_store_explicit(&s_maximum_raw, record->maximum_raw,
                          memory_order_relaxed);
    atomic_store_explicit(&s_valid, true, memory_order_release);
}

esp_err_t app_volume_calibration_init(void)
{
    atomic_store_explicit(&s_valid, false, memory_order_release);
    nvs_handle_t handle = 0;
    esp_err_t ret = nvs_open("pot_cal", NVS_READONLY, &handle);
    if (ret == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (ret != ESP_OK) return ret;

    volume_cal_record_t record = {0};
    size_t size = sizeof(record);
    ret = nvs_get_blob(handle, "endpoints", &record, &size);
    nvs_close(handle);
    if (ret == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (ret != ESP_OK) return ret;
    if (size != sizeof(record) || !record_valid(&record)) {
        ESP_LOGW(TAG, "Ignoring invalid persisted potentiometer calibration");
        return ESP_ERR_INVALID_CRC;
    }
    publish(&record);
    ESP_LOGI(TAG, "Persisted potentiometer calibration loaded");
    return ESP_OK;
}

void app_volume_calibration_get(app_volume_calibration_t *out)
{
    if (out == NULL) return;
    out->valid = atomic_load_explicit(&s_valid, memory_order_acquire);
    out->minimum_raw = atomic_load_explicit(&s_minimum_raw,
                                            memory_order_relaxed);
    out->maximum_raw = atomic_load_explicit(&s_maximum_raw,
                                            memory_order_relaxed);
}

esp_err_t app_volume_calibration_commit(int32_t minimum_raw,
                                        int32_t maximum_raw)
{
    if (!endpoints_valid(minimum_raw, maximum_raw)) return ESP_ERR_INVALID_ARG;
    volume_cal_record_t record = {
        .magic = VOLUME_CAL_MAGIC,
        .version = VOLUME_CAL_VERSION,
        .size = sizeof(volume_cal_record_t),
        .minimum_raw = minimum_raw,
        .maximum_raw = maximum_raw,
    };
    record.crc32 = record_crc(&record);

    nvs_handle_t handle = 0;
    esp_err_t ret = nvs_open("pot_cal", NVS_READWRITE, &handle);
    if (ret == ESP_OK) ret = nvs_set_blob(handle, "endpoints", &record,
                                          sizeof(record));
    if (ret == ESP_OK) ret = nvs_commit(handle);
    if (handle != 0) nvs_close(handle);
    if (ret == ESP_OK) {
        publish(&record);
        ESP_LOGI(TAG, "Potentiometer calibration saved");
    }
    return ret;
}

bool app_volume_calibration_map_raw(int32_t raw, uint8_t *out_percent)
{
    if (out_percent == NULL ||
        !atomic_load_explicit(&s_valid, memory_order_acquire)) return false;
    int32_t minimum_raw = atomic_load_explicit(&s_minimum_raw,
                                               memory_order_relaxed);
    int32_t maximum_raw = atomic_load_explicit(&s_maximum_raw,
                                               memory_order_relaxed);
    int32_t span = maximum_raw - minimum_raw;
    if (!endpoints_valid(minimum_raw, maximum_raw) || span == 0) return false;

    /* Calibration captures observed endpoints, but normal ADC noise can leave
     * a stationary knob a few counts short. Snap the outer 1% of the learned
     * range so full travel always produces exact 0% and 100% values. */
    int32_t absolute_span = span > 0 ? span : -span;
    int32_t endpoint_tolerance = (absolute_span + 99) / 100;
    int32_t distance_from_minimum = raw - minimum_raw;
    if (distance_from_minimum < 0) distance_from_minimum = -distance_from_minimum;
    if (distance_from_minimum <= endpoint_tolerance) {
        *out_percent = 0U;
        return true;
    }
    int32_t distance_from_maximum = raw - maximum_raw;
    if (distance_from_maximum < 0) distance_from_maximum = -distance_from_maximum;
    if (distance_from_maximum <= endpoint_tolerance) {
        *out_percent = 100U;
        return true;
    }

    int32_t percent = ((raw - minimum_raw) * 100 +
                       (span > 0 ? span / 2 : span / 2)) / span;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    *out_percent = (uint8_t)percent;
    return true;
}
