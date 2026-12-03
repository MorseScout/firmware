#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    RECEIVE_BOOK_CHUNK_MIN_WPM = 15,
    RECEIVE_BOOK_CHUNK_TARGET_MS = 22000,
    RECEIVE_BOOK_CHUNK_HARD_MAX_MS = 40000,
    RECEIVE_BOOK_CHUNK_HARD_MAX_BYTES = 45,
};

typedef uint32_t (*receive_book_chunk_duration_fn)(const char *text,
                                                    size_t start,
                                                    size_t end,
                                                    uint16_t planning_wpm,
                                                    void *context);

/* Return the exclusive end of the next phrase-sized chunk. The duration
 * callback lets firmware and host tests use the exact same boundary planner
 * while measuring Morse with their own encoder. */
size_t receive_book_chunk_end(const char *text, size_t text_length,
                              size_t start, uint16_t user_wpm,
                              receive_book_chunk_duration_fn duration,
                              void *context);

#ifdef __cplusplus
}
#endif
