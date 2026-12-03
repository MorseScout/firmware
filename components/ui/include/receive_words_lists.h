#pragma once

#include "esp_err.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    RECEIVE_WORDS_LISTS_MAX = 32,
    RECEIVE_WORDS_LIST_FILENAME_MAX = 64,
    RECEIVE_WORDS_LIST_PATH_MAX = 128,
};

esp_err_t receive_words_lists_refresh(void);
size_t receive_words_lists_count(void);
const char *receive_words_lists_name(size_t index);
const char *receive_words_lists_filename(size_t index);
const char *receive_words_lists_path(size_t index);

#ifdef __cplusplus
}
#endif
