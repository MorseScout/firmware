/*
 * ESP-IDF glue for the vendored wolfCrypt (Wi-Fi Stage 5 PKCS#12 import).
 *
 * The Espressif hardware-crypto port is deliberately not vendored (see
 * include/user_settings.h), so the only platform hook wolfCrypt needs is an
 * entropy source for its DRBG.
 */

#include "esp_random.h"

/* Seeds wolfCrypt's DRBG. Wired up via CUSTOM_RAND_GENERATE_SEED.
 *
 * esp_fill_random() draws from the hardware RNG. On this board the RNG is
 * properly seeded at the time the importer runs: Wi-Fi/BT is up (the C6 link is
 * live) and the SAR ADC is active, which are the conditions the ESP-IDF docs
 * require for true randomness. Import is user-initiated well after boot, never
 * during early start-up.
 *
 * Returns 0 on success, as wolfCrypt expects.
 */
int wc_stage5_seed(unsigned char *output, unsigned int sz)
{
    if (output == NULL) {
        return -1;
    }
    esp_fill_random(output, (size_t)sz);
    return 0;
}
