#pragma once

#include "esp_err.h"
#include "ui_app.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RECEIVE_BOOK_PATH_LEN 256

// Book playback and indexing run asynchronously. The path/layout are copied
// when opening; stop is coordinated with the shared activity worker before a
// replacement book is opened.
esp_err_t receive_book_init(void);
esp_err_t receive_book_open(const char *path,
                            const ui_receive_book_layout_t *layout);
esp_err_t receive_book_reopen_last(const ui_receive_book_layout_t *layout);
void receive_book_stop(void);
void receive_book_set_playing(bool playing);
void receive_book_set_talk_enabled(bool enabled);
bool receive_book_talk_enabled(void);
void receive_book_seek_page_delta(int32_t delta);
void receive_book_peek_page_delta(int32_t delta);
void receive_book_seek_word_delta(int32_t delta);
void receive_book_seek_page(uint32_t page);
void receive_book_peek_line(uint32_t line);
void receive_book_checkpoint(void);
bool receive_book_active(void);

#ifdef __cplusplus
}
#endif
