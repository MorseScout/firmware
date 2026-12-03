#include "receive_book.h"
#include "receive_book_chunker.h"
#include "activity_worker.h"

#include "app_morse.h"
#include "app_settings.h"
#include "app_task_config.h"
#include "morse_audio.h"
#include "sanotts_engine.h"
#include "cw_abbreviations.h"
#include "ui_events.h"
#include "esp_check.h"
#include "esp_rom_crc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include <ctype.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static const char *TAG = "receive_book";

enum {
    BOOK_MAX_BYTES = 8 * 1024 * 1024,
    BOOK_MAX_PAGES = 32768,
    BOOK_COMMAND_QUEUE_LEN = 32,
    BOOK_TEXT_EVENT_LEN = UI_RECEIVE_BOOK_TEXT_LEN,
    BOOK_POSITION_COUNT = 16,
    BOOK_POSITION_STORE_VERSION = 2,
    BOOK_CHECKPOINT_MS = 30000,
    BOOK_START_WAIT_MS = 5000,
    BOOK_TTS_MAX_TEXT = 512,
    BOOK_TTS_MAX_SECONDS = 30,
    BOOK_TTS_MAX_SAMPLES = SANOTTS_SAMPLE_RATE_HZ * BOOK_TTS_MAX_SECONDS,
    BOOK_TTS_STACK = 64 * 1024,
    BOOK_TTS_PRIORITY = 5,
};

typedef enum {
    BOOK_CMD_OPEN = 0,
    BOOK_CMD_OPEN_LAST,
    BOOK_CMD_PLAY,
    BOOK_CMD_PAUSE,
    BOOK_CMD_STOP,
    BOOK_CMD_PAGE_DELTA,
    BOOK_CMD_PEEK_PAGE_DELTA,
    BOOK_CMD_PEEK_LINE_ABSOLUTE,
    BOOK_CMD_WORD_DELTA,
    BOOK_CMD_PAGE_ABSOLUTE,
    BOOK_CMD_CHECKPOINT,
} book_cmd_type_t;

/* Commands copy paths and the UI's layout snapshot by value. The worker can
 * index text without dereferencing transient UI objects or caller stack data.
 * stop_generation distinguishes work queued before a cancellation boundary. */
typedef struct {
    book_cmd_type_t type;
    uint32_t stop_generation;
    int32_t value;
    ui_receive_book_layout_t layout;
    char path[RECEIVE_BOOK_PATH_LEN];
} book_cmd_t;

typedef struct {
    uint32_t path_hash;
    uint32_t size;
    int64_t mtime;
    uint32_t sample_crc;
    uint32_t cursor;
    uint16_t page;
    uint16_t reserved;
    uint32_t lru;
} book_position_t;

typedef struct {
    uint32_t version;
    uint32_t next_lru;
    book_position_t records[BOOK_POSITION_COUNT];
} book_position_store_t;

typedef struct {
    char *text;
    size_t length;
    uint32_t *pages;
    uint32_t page_count;
    uint32_t line_count;
    uint32_t cursor;
    ui_receive_book_layout_t layout;
    int32_t peek_line;
    uint32_t generation;
    uint32_t file_size;
    int64_t mtime;
    uint32_t sample_crc;
    char path[RECEIVE_BOOK_PATH_LEN];
    char title[UI_RECEIVE_BOOK_TITLE_LEN];
    bool loaded;
    bool playing;
    bool indexing;
    /* A chunk whose Morse was sent but whose speech a pause or seek cut
     * short. The cursor stays at unspoken_end; a resume replays the speech.
     * When it was already synthesized, its audio stays in s_book_tts_pcm
     * (unspoken_samples > 0) and is replayed from its start without
     * synthesizing again, which would delay the resume by seconds. */
    bool unspoken;
    uint32_t unspoken_start;
    uint32_t unspoken_end;
    size_t unspoken_samples;
    bool unspoken_conditioned;
    TickType_t last_checkpoint;
} book_state_t;

static QueueHandle_t s_queue;
static book_state_t s_book;
static _Atomic bool s_active;
static atomic_uint s_stop_generation;
static uint32_t s_worker_stop_generation;
/* Halt latch, like the stop latch: pause and the seeks raise it before they
 * queue their command, and the worker lowers it when it reads its queue.
 * Speech and synthesis watch it, because a pause can arrive when no audio is
 * playing for the abort to stop. Peeks do not raise it. */
static atomic_uint s_halt_generation;
static uint32_t s_worker_halt_generation;
static book_cmd_t s_start_command;
static _Atomic bool s_talk_enabled = true;
static int16_t *s_book_tts_pcm;

static uint32_t resume_cursor_for(uint32_t cursor);

static void book_forget_unspoken(void)
{
    s_book.unspoken = false;
}

static bool book_has_unspoken(void)
{
    return s_book.unspoken && s_book.cursor == s_book.unspoken_end &&
           atomic_load_explicit(&s_talk_enabled, memory_order_acquire);
}

/* samples is 0 when the speech was cut off before synthesis finished. */
static void book_keep_unspoken(size_t start, size_t end, size_t samples,
                               bool conditioned)
{
    s_book.unspoken = true;
    s_book.unspoken_start = (uint32_t)start;
    s_book.unspoken_end = (uint32_t)end;
    s_book.unspoken_samples = samples;
    s_book.unspoken_conditioned = samples > 0U && conditioned;
}

typedef struct {
    char text[BOOK_TTS_MAX_TEXT];
    int16_t *pcm;
    size_t samples;
    esp_err_t result;
    SemaphoreHandle_t done;
    uint32_t generation;
    atomic_bool cancelled;
    bool ready;
    bool conditioned;
} book_tts_job_t;

static bool book_stop_pending(void)
{
    return atomic_load_explicit(&s_stop_generation, memory_order_acquire) !=
           s_worker_stop_generation;
}

static void book_request_halt(void)
{
    atomic_fetch_add_explicit(&s_halt_generation, 1U, memory_order_release);
}

static bool book_halt_pending(void)
{
    return atomic_load_explicit(&s_halt_generation, memory_order_acquire) !=
           s_worker_halt_generation;
}

static bool book_command_pending(void)
{
    return book_stop_pending() ||
           (s_queue != NULL && uxQueueMessagesWaiting(s_queue) > 0U);
}

static uint32_t hash_path(const char *path)
{
    uint32_t hash = 2166136261U;
    for (const unsigned char *p = (const unsigned char *)path; p && *p; p++) {
        hash ^= *p;
        hash *= 16777619U;
    }
    return hash;
}

static bool utf8_decode(const uint8_t *data, size_t len, size_t *used, uint32_t *cp)
{
    if (len == 0U || used == NULL || cp == NULL) return false;
    uint8_t b0 = data[0];
    if (b0 < 0x80U) {
        *cp = b0;
        *used = 1;
        return true;
    }
    size_t need;
    uint32_t value;
    if (b0 >= 0xC2U && b0 <= 0xDFU) {
        need = 2; value = b0 & 0x1FU;
    } else if (b0 >= 0xE0U && b0 <= 0xEFU) {
        need = 3; value = b0 & 0x0FU;
    } else if (b0 >= 0xF0U && b0 <= 0xF4U) {
        need = 4; value = b0 & 0x07U;
    } else {
        return false;
    }
    if (len < need) return false;
    for (size_t i = 1; i < need; i++) {
        if ((data[i] & 0xC0U) != 0x80U) return false;
        value = (value << 6U) | (data[i] & 0x3FU);
    }
    if ((need == 3U && value < 0x800U) ||
        (need == 4U && value < 0x10000U) ||
        value > 0x10FFFFU || (value >= 0xD800U && value <= 0xDFFFU)) {
        return false;
    }
    *cp = value;
    *used = need;
    return true;
}

static size_t utf8_encode(uint32_t cp, char out[4])
{
    if (cp <= 0x7FU) {
        out[0] = (char)cp; return 1;
    }
    if (cp <= 0x7FFU) {
        out[0] = (char)(0xC0U | (cp >> 6U));
        out[1] = (char)(0x80U | (cp & 0x3FU));
        return 2;
    }
    if (cp <= 0xFFFFU) {
        out[0] = (char)(0xE0U | (cp >> 12U));
        out[1] = (char)(0x80U | ((cp >> 6U) & 0x3FU));
        out[2] = (char)(0x80U | (cp & 0x3FU));
        return 3;
    }
    out[0] = (char)(0xF0U | (cp >> 18U));
    out[1] = (char)(0x80U | ((cp >> 12U) & 0x3FU));
    out[2] = (char)(0x80U | ((cp >> 6U) & 0x3FU));
    out[3] = (char)(0x80U | (cp & 0x3FU));
    return 4;
}

static bool is_rejected_control(uint32_t cp)
{
    return (cp < 0x20U && cp != '\n' && cp != '\r' && cp != '\t') ||
           (cp >= 0x7FU && cp <= 0x9FU);
}

static void append_normalized_separator(char *text, size_t *length,
                                        uint32_t newline_count,
                                        bool horizontal_space)
{
    if (*length == 0U) return;

    if (newline_count >= 2U) {
        /*
         * Plain-text books are commonly hard-wrapped. Preserve a blank-line
         * boundary as one paragraph break, but do not reproduce the blank
         * display row: the viewport supplies its own visual line wrapping.
         */
        text[(*length)++] = '\n';
    } else if (newline_count == 1U || horizontal_space) {
        text[(*length)++] = ' ';
    }
}

static esp_err_t normalize_utf8(const uint8_t *raw, size_t raw_len,
                                char **out_text, size_t *out_len)
{
    char *normalized = heap_caps_malloc(raw_len + 1U,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (normalized == NULL) return ESP_ERR_NO_MEM;

    size_t src = 0;
    size_t dst = 0;
    uint32_t pending_newlines = 0U;
    bool pending_horizontal_space = false;
    if (raw_len >= 3U && raw[0] == 0xEFU && raw[1] == 0xBBU && raw[2] == 0xBFU) {
        src = 3;
    }
    while (src < raw_len) {
        if ((src & 0x0FFFU) == 0U && book_command_pending()) {
            heap_caps_free(normalized);
            return ESP_ERR_INVALID_STATE;
        }
        size_t used = 0;
        uint32_t cp = 0;
        if (!utf8_decode(raw + src, raw_len - src, &used, &cp)) {
            heap_caps_free(normalized);
            return ESP_ERR_INVALID_RESPONSE;
        }
        src += used;
        if (cp == '\r') {
            if (src < raw_len && raw[src] == '\n') src++;
            cp = '\n';
        }
        if (cp == 0U || is_rejected_control(cp)) {
            heap_caps_free(normalized);
            return ESP_ERR_INVALID_RESPONSE;
        }
        if (cp == '\n') {
            if (pending_newlines < UINT32_MAX) pending_newlines++;
            pending_horizontal_space = false;
            continue;
        }
        if (cp == ' ' || cp == '\t' || cp == 0xA0U) {
            if (pending_newlines == 0U) pending_horizontal_space = true;
            continue;
        }

        append_normalized_separator(normalized, &dst, pending_newlines,
                                    pending_horizontal_space);
        pending_newlines = 0U;
        pending_horizontal_space = false;
        char encoded[4];
        size_t encoded_len = utf8_encode(cp, encoded);
        memcpy(normalized + dst, encoded, encoded_len);
        dst += encoded_len;
    }
    normalized[dst] = '\0';
    *out_text = normalized;
    *out_len = dst;
    return ESP_OK;
}

static size_t next_codepoint(const char *text, size_t length, size_t pos,
                             uint32_t *cp)
{
    size_t used = 0;
    if (pos >= length ||
        !utf8_decode((const uint8_t *)text + pos, length - pos, &used, cp)) {
        return length;
    }
    return pos + used;
}

static uint16_t glyph_width(const book_state_t *book, uint32_t cp)
{
    uint16_t width = cp < UI_RECEIVE_BOOK_GLYPH_COUNT ?
                     book->layout.glyph_width_px[cp] : 0U;
    return width > 0U ? width : book->layout.fallback_width_px;
}

static bool is_wrap_break(uint32_t cp)
{
    // Keep this aligned with CONFIG_LV_TXT_BREAK_CHARS. Pagination and the
    // LVGL span viewport must choose the same legal word-wrap boundaries.
    return cp == ' ' || cp == ',' || cp == '.' || cp == ';' || cp == ':' ||
           cp == '-' || cp == '_' || cp == ')' || cp == '}';
}

static size_t next_line_start(const book_state_t *book, size_t start)
{
    size_t pos = start;
    size_t last_wrap = SIZE_MAX;
    int32_t line_width = 0;
    bool has_glyph = false;
    while (pos < book->length) {
        size_t before = pos;
        uint32_t cp;
        pos = next_codepoint(book->text, book->length, pos, &cp);
        if (cp == '\n') return pos;
        int32_t candidate = line_width + (has_glyph ?
                            book->layout.letter_space_px : 0) +
                            glyph_width(book, cp);
        if (candidate > book->layout.width_px) {
            if (last_wrap != SIZE_MAX && last_wrap > start) return last_wrap;
            return before > start ? before : pos;
        }
        line_width = candidate;
        has_glyph = true;
        if (is_wrap_break(cp)) last_wrap = pos;
        if (pos <= before) break;
    }
    return book->length;
}

static esp_err_t build_page_index(book_state_t *book)
{
    uint32_t *pages = heap_caps_malloc(BOOK_MAX_PAGES * sizeof(uint32_t),
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (pages == NULL) return ESP_ERR_NO_MEM;
    uint32_t count = 0;
    uint32_t line_count = 0;
    size_t pos = 0;
    while (pos < book->length) {
        if (book_command_pending()) {
            heap_caps_free(pages);
            return ESP_ERR_INVALID_STATE;
        }
        if (count >= BOOK_MAX_PAGES) {
            heap_caps_free(pages);
            return ESP_ERR_INVALID_SIZE;
        }
        pages[count++] = (uint32_t)pos;
        for (uint16_t row = 0; row < book->layout.rows &&
                               pos < book->length; row++) {
            size_t next = next_line_start(book, pos);
            if (next <= pos) next = pos + 1U;
            pos = next;
            line_count++;
        }
    }
    if (count == 0U) {
        heap_caps_free(pages);
        return ESP_ERR_INVALID_SIZE;
    }
    book->pages = pages;
    book->page_count = count;
    book->line_count = line_count;
    return ESP_OK;
}

static uint32_t page_for_cursor(const book_state_t *book, uint32_t cursor)
{
    uint32_t lo = 0, hi = book->page_count;
    while (lo + 1U < hi) {
        uint32_t mid = lo + (hi - lo) / 2U;
        if (book->pages[mid] <= cursor) lo = mid;
        else hi = mid;
    }
    return lo;
}

static uint32_t page_end(const book_state_t *book, uint32_t page)
{
    return page + 1U < book->page_count ? book->pages[page + 1U] :
                                         (uint32_t)book->length;
}

static uint32_t line_for_cursor(const book_state_t *book, uint32_t cursor)
{
    if (cursor >= book->length) return book->line_count - 1U;
    uint32_t page = page_for_cursor(book, cursor);
    uint32_t line = page * book->layout.rows;
    size_t pos = book->pages[page];
    size_t end = page_end(book, page);
    while (pos < cursor && pos < end) {
        size_t next = next_line_start(book, pos);
        if (next <= pos || next > cursor) break;
        pos = next;
        line++;
    }
    return line;
}

static uint32_t cursor_for_line(const book_state_t *book, uint32_t line)
{
    if (line >= book->line_count) line = book->line_count - 1U;
    uint32_t page = line / book->layout.rows;
    uint32_t row = line % book->layout.rows;
    if (page >= book->page_count) page = book->page_count - 1U;
    size_t pos = book->pages[page];
    size_t end = page_end(book, page);
    for (uint32_t i = 0; i < row && pos < end; i++) {
        size_t next = next_line_start(book, pos);
        if (next <= pos) break;
        pos = next;
    }
    return (uint32_t)pos;
}

static uint32_t cursor_after_lines(const book_state_t *book, uint32_t cursor,
                                   uint16_t line_count)
{
    size_t pos = cursor;
    for (uint16_t line = 0U;
         line < line_count && pos < book->length; line++) {
        size_t next = next_line_start(book, pos);
        if (next <= pos) break;
        pos = next;
    }
    return (uint32_t)pos;
}

static void title_from_path(const char *path, char *dst, size_t dst_len)
{
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    size_t copy_len = strnlen(base, dst_len - 1U);
    memcpy(dst, base, copy_len);
    dst[copy_len] = '\0';
    size_t len = strlen(dst);
    if (len >= 4U && strcasecmp(dst + len - 4U, ".txt") == 0) {
        dst[len - 4U] = '\0';
    }
}

static bool has_txt_extension(const char *path)
{
    size_t len = strlen(path);
    return len >= 4U && strcasecmp(path + len - 4U, ".txt") == 0;
}

static size_t format_viewport_text(const book_state_t *book, uint32_t start,
                                   uint32_t end, uint32_t reveal_cursor,
                                   char *output, size_t output_size,
                                   uint32_t *sent_bytes)
{
    if (output == NULL || output_size == 0U || sent_bytes == NULL) return 0U;

    size_t source_pos = start;
    size_t output_pos = 0U;
    bool sent_mapped = false;
    *sent_bytes = 0U;

    while (source_pos < end && output_pos + 1U < output_size) {
        size_t next = next_line_start(book, source_pos);
        if (next <= source_pos || next > end) next = end;

        size_t source_len = next - source_pos;
        size_t available = output_size - output_pos - 1U;
        size_t copy_len = source_len < available ? source_len : available;

        if (!sent_mapped) {
            if (reveal_cursor <= source_pos) {
                *sent_bytes = (uint32_t)output_pos;
                sent_mapped = true;
            } else if (reveal_cursor < next) {
                size_t revealed = reveal_cursor - source_pos;
                if (revealed > copy_len) revealed = copy_len;
                *sent_bytes = (uint32_t)(output_pos + revealed);
                sent_mapped = true;
            }
        }

        memcpy(output + output_pos, book->text + source_pos, copy_len);
        output_pos += copy_len;
        if (copy_len != source_len) break;

        bool has_source_newline =
            next > source_pos && book->text[next - 1U] == '\n';
        if (!has_source_newline && next < end &&
            output_pos + 1U < output_size) {
            // Pagination is calculated before playback. Materialize every soft
            // wrap so LVGL never reflows a word when the color span boundary
            // moves through it character-by-character.
            output[output_pos++] = '\n';
        }

        source_pos = next;
        if (!sent_mapped && reveal_cursor <= source_pos) {
            *sent_bytes = (uint32_t)output_pos;
            sent_mapped = true;
        }
    }

    output[output_pos] = '\0';
    if (!sent_mapped) *sent_bytes = (uint32_t)output_pos;
    return output_pos;
}

static void post_state_for_cursor(const char *error, uint32_t view_cursor,
                                  uint32_t reveal_cursor)
{
    ui_receive_book_state_t *state = ui_receive_book_state_acquire();
    if (state == NULL) {
        ESP_LOGW(TAG, "Receive Book snapshot pool exhausted");
        return;
    }
    ui_event_t event = {
        .type = UI_EVENT_RECEIVE_BOOK_STATE,
        .data.receive_book = state,
    };
    state->generation = s_book.generation;
    state->loaded = s_book.loaded;
    state->indexing = s_book.indexing;
    state->playing = s_book.playing;
    snprintf(state->title, sizeof(state->title), "%s", s_book.title);
    if (error != NULL) snprintf(state->error, sizeof(state->error), "%s", error);

    if (s_book.loaded && s_book.page_count > 0U) {
        if (view_cursor > s_book.length) view_cursor = (uint32_t)s_book.length;
        if (reveal_cursor < view_cursor) reveal_cursor = view_cursor;
        if (reveal_cursor > s_book.length) {
            reveal_cursor = (uint32_t)s_book.length;
        }
        uint32_t playback_page = page_for_cursor(&s_book, view_cursor);
        uint32_t playback_line = line_for_cursor(&s_book, view_cursor);
        uint32_t top_line;
        uint32_t start;
        uint32_t end;
        if (s_book.peek_line >= 0) {
            top_line = (uint32_t)s_book.peek_line;
            if (top_line >= s_book.line_count) {
                top_line = s_book.line_count - 1U;
            }
            start = cursor_for_line(&s_book, top_line);
            end = cursor_after_lines(&s_book, start, s_book.layout.rows);
        } else {
            top_line = playback_page * s_book.layout.rows;
            start = s_book.pages[playback_page];
            end = page_end(&s_book, playback_page);
        }
        uint32_t page = page_for_cursor(&s_book, start);
        (void)format_viewport_text(&s_book, start, end, reveal_cursor,
                                   state->text, sizeof(state->text),
                                   &state->sent_bytes);
        state->current_page = page + 1U;
        state->total_pages = s_book.page_count;
        state->current_line =
            (s_book.peek_line >= 0 ? top_line : playback_line) + 1U;
        state->total_lines = s_book.line_count;
        state->lines_per_page = s_book.layout.rows;
        state->can_back = view_cursor > 0U;
        state->can_forward = view_cursor < s_book.length;
        // The last chunk's interrupted speech can still be resumed at EOF.
        state->can_play = state->can_forward || book_has_unspoken();
    }
    if (ui_event_post(&event) != ESP_OK) {
        ui_receive_book_state_release(state);
    }
}

static void post_state(const char *error)
{
    post_state_for_cursor(error, s_book.cursor, s_book.cursor);
}

static esp_err_t load_position_store(book_position_store_t *store)
{
    memset(store, 0, sizeof(*store));
    store->version = BOOK_POSITION_STORE_VERSION;
    store->next_lru = 1;
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("recv_book", NVS_READONLY, &handle);
    if (ret == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (ret != ESP_OK) return ret;
    size_t size = sizeof(*store);
    ret = nvs_get_blob(handle, "positions", store, &size);
    nvs_close(handle);
    if (ret == ESP_ERR_NVS_NOT_FOUND) {
        memset(store, 0, sizeof(*store));
        store->version = BOOK_POSITION_STORE_VERSION;
        store->next_lru = 1;
        return ESP_OK;
    }
    if (ret != ESP_OK || size != sizeof(*store) ||
        store->version != BOOK_POSITION_STORE_VERSION) {
        memset(store, 0, sizeof(*store));
        store->version = BOOK_POSITION_STORE_VERSION;
        store->next_lru = 1;
    }
    return ESP_OK;
}

static esp_err_t load_last_book_path(char *path, size_t path_len)
{
    if (path == NULL || path_len == 0U) return ESP_ERR_INVALID_ARG;
    path[0] = '\0';
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("recv_book", NVS_READONLY, &handle);
    if (ret != ESP_OK) return ret;
    size_t required = path_len;
    ret = nvs_get_str(handle, "last_path", path, &required);
    nvs_close(handle);
    if (ret == ESP_OK && path[0] == '\0') return ESP_ERR_NVS_NOT_FOUND;
    return ret;
}

static void save_last_book_path(void)
{
    if (!s_book.loaded || s_book.path[0] == '\0') return;
    nvs_handle_t handle;
    if (nvs_open("recv_book", NVS_READWRITE, &handle) != ESP_OK) return;
    if (nvs_set_str(handle, "last_path", s_book.path) == ESP_OK) {
        (void)nvs_commit(handle);
    }
    nvs_close(handle);
}

static bool fingerprint_matches(const book_position_t *record)
{
    return record->path_hash == hash_path(s_book.path) &&
           record->size == s_book.file_size &&
           record->mtime == s_book.mtime &&
           record->sample_crc == s_book.sample_crc;
}

static void restore_position(void)
{
    book_position_store_t store;
    if (load_position_store(&store) != ESP_OK) return;
    for (size_t i = 0; i < BOOK_POSITION_COUNT; i++) {
        if (fingerprint_matches(&store.records[i])) {
            uint32_t saved_cursor = store.records[i].cursor <= s_book.length ?
                                    store.records[i].cursor : 0U;
            s_book.cursor = resume_cursor_for(saved_cursor);
            return;
        }
    }
}

static void persist_position(void)
{
    if (!s_book.loaded || s_book.path[0] == '\0') return;
    book_position_store_t store;
    if (load_position_store(&store) != ESP_OK) return;
    size_t target = BOOK_POSITION_COUNT;
    uint32_t oldest = UINT32_MAX;
    for (size_t i = 0; i < BOOK_POSITION_COUNT; i++) {
        if (store.records[i].path_hash == hash_path(s_book.path)) {
            target = i;
            break;
        }
        if (store.records[i].path_hash == 0U) {
            target = i;
            break;
        }
        if (store.records[i].lru < oldest) {
            oldest = store.records[i].lru;
            target = i;
        }
    }
    if (target >= BOOK_POSITION_COUNT) return;
    uint32_t resume_cursor = resume_cursor_for(s_book.cursor);
    store.records[target] = (book_position_t) {
        .path_hash = hash_path(s_book.path),
        .size = s_book.file_size,
        .mtime = s_book.mtime,
        .sample_crc = s_book.sample_crc,
        .cursor = resume_cursor,
        .page = (uint16_t)(page_for_cursor(&s_book, resume_cursor) + 1U),
        .lru = store.next_lru++,
    };
    nvs_handle_t handle;
    if (nvs_open("recv_book", NVS_READWRITE, &handle) == ESP_OK) {
        if (nvs_set_blob(handle, "positions", &store, sizeof(store)) == ESP_OK) {
            (void)nvs_commit(handle);
        }
        nvs_close(handle);
    }
    s_book.last_checkpoint = xTaskGetTickCount();
}

static void free_book(void)
{
    heap_caps_free(s_book.text);
    heap_caps_free(s_book.pages);
    s_book.text = NULL;
    s_book.pages = NULL;
    s_book.length = 0;
    s_book.page_count = 0;
    s_book.line_count = 0;
    s_book.cursor = 0;
    s_book.loaded = false;
    s_book.playing = false;
    s_book.indexing = false;
    s_book.peek_line = -1;
    heap_caps_free(s_book_tts_pcm);
    s_book_tts_pcm = NULL;
}

static ui_receive_book_layout_t normalized_layout(
    const ui_receive_book_layout_t *layout)
{
    ui_receive_book_layout_t result = {0};
    if (layout != NULL) result = *layout;
    if (result.width_px == 0U) result.width_px = 952U;
    if (result.rows == 0U) result.rows = 10U;
    if (result.fallback_width_px == 0U) result.fallback_width_px = 17U;
    return result;
}

static esp_err_t rebuild_page_index(const ui_receive_book_layout_t *layout)
{
    ui_receive_book_layout_t old_layout = s_book.layout;
    uint32_t *old_pages = s_book.pages;
    uint32_t old_page_count = s_book.page_count;
    uint32_t old_line_count = s_book.line_count;
    s_book.layout = normalized_layout(layout);
    s_book.pages = NULL;
    s_book.page_count = 0U;
    s_book.line_count = 0U;
    esp_err_t ret = build_page_index(&s_book);
    if (ret != ESP_OK) {
        s_book.layout = old_layout;
        s_book.pages = old_pages;
        s_book.page_count = old_page_count;
        s_book.line_count = old_line_count;
        return ret;
    }
    heap_caps_free(old_pages);
    s_book.peek_line = -1;
    return ESP_OK;
}

static uint32_t sample_crc(const uint8_t *raw, size_t length)
{
    const size_t sample = 4096U;
    uint32_t crc = 0;
    size_t first = length < sample ? length : sample;
    crc = esp_rom_crc32_le(crc, raw, first);
    if (length > first) {
        size_t last = length - first < sample ? length - first : sample;
        crc = esp_rom_crc32_le(crc, raw + length - last, last);
    }
    return crc;
}

static const char *load_error_text(esp_err_t ret)
{
    if (ret == ESP_ERR_INVALID_SIZE) return "BOOK IS EMPTY OR TOO LARGE";
    if (ret == ESP_ERR_INVALID_RESPONSE) return "INVALID UTF-8 BOOK";
    if (ret == ESP_ERR_NO_MEM) return "NOT ENOUGH MEMORY";
    if (ret == ESP_ERR_INVALID_STATE) return "INDEXING CANCELLED";
    return "BOOK READ ERROR";
}

static void handle_open(const book_cmd_t *cmd)
{
    persist_position();
    (void)morse_audio_abort();
    free_book();
    book_forget_unspoken();
    s_book.generation++;
    s_book.indexing = true;
    s_book.peek_line = -1;
    snprintf(s_book.path, sizeof(s_book.path), "%s", cmd->path);
    title_from_path(cmd->path, s_book.title, sizeof(s_book.title));
    s_book.layout = normalized_layout(&cmd->layout);
    post_state(NULL);

    if (!has_txt_extension(cmd->path)) {
        s_book.indexing = false;
        post_state("ONLY TXT BOOKS ARE SUPPORTED");
        return;
    }

    struct stat st = {0};
    int stat_result = stat(cmd->path, &st);
    if (stat_result != 0 || !S_ISREG(st.st_mode) ||
        st.st_size <= 0 || st.st_size > BOOK_MAX_BYTES) {
        s_book.indexing = false;
        post_state(stat_result == 0 && st.st_size == 0 ?
                   "BOOK IS EMPTY" : "BOOK OPEN ERROR");
        return;
    }
    FILE *file = fopen(cmd->path, "rb");
    if (file == NULL) {
        s_book.indexing = false;
        post_state("BOOK READ ERROR");
        return;
    }
    uint8_t *raw = heap_caps_malloc((size_t)st.st_size,
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (raw == NULL) {
        fclose(file);
        s_book.indexing = false;
        post_state("NOT ENOUGH MEMORY");
        return;
    }
    size_t got = 0;
    while (got < (size_t)st.st_size && !book_command_pending()) {
        size_t remaining = (size_t)st.st_size - got;
        size_t chunk = remaining > 65536U ? 65536U : remaining;
        size_t read_now = fread(raw + got, 1, chunk, file);
        got += read_now;
        if (read_now != chunk) break;
    }
    bool io_error = ferror(file) != 0;
    bool cancelled = book_command_pending();
    fclose(file);
    if (cancelled || io_error || got != (size_t)st.st_size) {
        heap_caps_free(raw);
        s_book.indexing = false;
        post_state(cancelled ? "INDEXING CANCELLED" : "BOOK READ ERROR");
        return;
    }
    s_book.file_size = (uint32_t)st.st_size;
    s_book.mtime = (int64_t)st.st_mtime;
    s_book.sample_crc = sample_crc(raw, got);
    esp_err_t ret = normalize_utf8(raw, got, &s_book.text, &s_book.length);
    heap_caps_free(raw);
    if (ret == ESP_OK && s_book.length == 0U) ret = ESP_ERR_INVALID_SIZE;
    if (ret == ESP_OK) ret = build_page_index(&s_book);
    if (ret != ESP_OK) {
        free_book();
        post_state(load_error_text(ret));
        return;
    }
    s_book.loaded = true;
    s_book.indexing = false;
    s_book.playing = false;
    restore_position();
    save_last_book_path();
    s_book.last_checkpoint = xTaskGetTickCount();
    atomic_store_explicit(&s_active, true, memory_order_release);
    post_state(NULL);
    ESP_LOGI(TAG, "indexed '%s': %u bytes, %u pages (%u px x %u rows)",
             s_book.title, (unsigned)s_book.length,
             (unsigned)s_book.page_count,
             (unsigned)s_book.layout.width_px,
             (unsigned)s_book.layout.rows);
}

static bool is_word_core(uint32_t cp)
{
    if (cp < 128U) return isalnum((unsigned char)cp) != 0;
    return cp != 0x2013U && cp != 0x2014U && cp != 0x2018U &&
           cp != 0x2019U && cp != 0x201CU && cp != 0x201DU &&
           cp != 0x2026U;
}

static size_t previous_codepoint(const char *text, size_t length, size_t pos,
                                 uint32_t *cp)
{
    if (pos == 0U || pos > length) return pos;
    size_t start = pos - 1U;
    while (start > 0U &&
           (((uint8_t)text[start] & 0xC0U) == 0x80U)) {
        start--;
    }
    return next_codepoint(text, length, start, cp) == pos ? start : pos;
}

static bool is_word_member_at(size_t pos)
{
    if (pos >= s_book.length) return false;

    uint32_t cp;
    size_t next = next_codepoint(s_book.text, s_book.length, pos, &cp);
    if (is_word_core(cp)) return true;

    bool joiner = cp == '\'' || cp == '-' ||
                  cp == 0x2018U || cp == 0x2019U;
    if (!joiner || pos == 0U || next >= s_book.length) return false;

    uint32_t before_cp;
    uint32_t after_cp;
    size_t before = previous_codepoint(s_book.text, s_book.length, pos,
                                       &before_cp);
    (void)next_codepoint(s_book.text, s_book.length, next, &after_cp);
    return before < pos && is_word_core(before_cp) && is_word_core(after_cp);
}

static uint32_t resume_cursor_for(uint32_t cursor)
{
    size_t pos = cursor < s_book.length ? cursor : s_book.length;
    uint32_t cp;

    if (pos < s_book.length && is_word_member_at(pos)) {
        while (pos > 0U) {
            size_t before = previous_codepoint(s_book.text, s_book.length, pos,
                                               &cp);
            if (before == pos || !is_word_member_at(before)) break;
            pos = before;
        }
    } else {
        while (pos < s_book.length && !is_word_member_at(pos)) {
            size_t next = next_codepoint(s_book.text, s_book.length, pos, &cp);
            if (next <= pos) break;
            pos = next;
        }
    }
    return (uint32_t)pos;
}

static uint32_t seek_forward_word(uint32_t cursor)
{
    size_t pos = cursor < s_book.length ? cursor : s_book.length;
    uint32_t cp;

    while (pos < s_book.length && is_word_member_at(pos)) {
        pos = next_codepoint(s_book.text, s_book.length, pos, &cp);
    }
    while (pos < s_book.length && !is_word_member_at(pos)) {
        pos = next_codepoint(s_book.text, s_book.length, pos, &cp);
    }
    if (pos < s_book.length) return (uint32_t)pos;
    return (uint32_t)s_book.length;
}

static uint32_t seek_backward_word(uint32_t cursor)
{
    size_t pos = cursor < s_book.length ? cursor : s_book.length;
    uint32_t cp;

    /*
     * If playback is part-way through a word, first move past that entire
     * active word. Otherwise Back Word merely restarts it, which is especially
     * visible at higher WPM where the completed cursor advances rapidly.
     */
    while (pos > 0U) {
        size_t before = previous_codepoint(s_book.text, s_book.length, pos,
                                           &cp);
        if (before == pos || !is_word_member_at(before)) break;
        pos = before;
    }

    while (pos > 0U) {
        size_t before = previous_codepoint(s_book.text, s_book.length, pos,
                                           &cp);
        if (before == pos || is_word_member_at(before)) break;
        pos = before;
    }
    while (pos > 0U) {
        size_t before = previous_codepoint(s_book.text, s_book.length, pos,
                                           &cp);
        if (before == pos || !is_word_member_at(before)) break;
        pos = before;
    }
    return (uint32_t)pos;
}

static void seek_to(uint32_t cursor, bool checkpoint, bool preserve_playing)
{
    bool continue_playing = preserve_playing && s_book.playing;
    (void)morse_audio_abort();
    book_forget_unspoken();
    s_book.generation++;
    s_book.cursor = cursor > s_book.length ? (uint32_t)s_book.length : cursor;
    s_book.peek_line = -1;
    s_book.playing = continue_playing && s_book.cursor < s_book.length;
    if (checkpoint) persist_position();
    post_state(NULL);
}

static bool play_delay(bool tone, uint32_t ms, uint32_t generation)
{
    if (!s_book.playing || generation != s_book.generation ||
        book_stop_pending()) return false;
    esp_err_t ret = tone ? morse_audio_play_tone_ms(ms) :
                           morse_audio_play_silence_ms(ms);
    if (ret != ESP_OK && !book_command_pending() &&
        (ret != ESP_ERR_INVALID_STATE || !morse_audio_ready())) {
        s_book.playing = false;
        s_book.generation++;
        persist_position();
        post_state("AUDIO PLAYBACK FAILED");
    }
    return ret == ESP_OK && s_book.playing && generation == s_book.generation;
}

static bool play_pattern(const char *pattern, uint32_t dit_ms, uint32_t generation)
{
    for (size_t i = 0; pattern && pattern[i]; i++) {
        if (!play_delay(true, (pattern[i] == '-') ? dit_ms * 3U : dit_ms,
                        generation)) return false;
        if (pattern[i + 1U] && !play_delay(false, dit_ms, generation)) return false;
    }
    return pattern != NULL;
}

static bool book_tts_cancelled(void *context)
{
    const book_tts_job_t *job = context;
    return job == NULL ||
           atomic_load_explicit(&job->cancelled, memory_order_acquire) ||
           book_stop_pending() || book_halt_pending() ||
           job->generation != s_book.generation;
}

static void book_tts_task(void *arg)
{
    book_tts_job_t *job = arg;
    job->result = sanotts_engine_synthesize(job->text, job->pcm,
        BOOK_TTS_MAX_SAMPLES, &job->samples, NULL,
        book_tts_cancelled, job);
    xSemaphoreGive(job->done);
    vTaskDeleteWithCaps(NULL);
}

static bool book_tts_start(book_tts_job_t *job, int16_t *pcm,
                           const char *text, bool terminal,
                           uint32_t generation)
{
    if (job == NULL || pcm == NULL || text == NULL ||
        !atomic_load_explicit(&s_talk_enabled, memory_order_acquire)) return false;
    memset(job, 0, sizeof(*job));
    atomic_init(&job->cancelled, false);
    if (cw_abbreviations_format_speech(text, false, job->text,
                                       sizeof(job->text) - 2U) != ESP_OK)
        return false;
    size_t length = strlen(job->text);
    if (length == 0U || length + 2U >= sizeof(job->text)) return false;
    char last = job->text[length - 1U];
    if (last != '.' && last != '!' && last != '?' && last != ',' &&
        last != ';' && last != ':') job->text[length++] = terminal ? '.' : ',';
    job->text[length] = '\0';
    job->pcm = pcm;
    job->generation = generation;
    job->result = ESP_ERR_INVALID_STATE;
    job->done = xSemaphoreCreateBinary();
    if (job->done == NULL) return false;
    TaskHandle_t task = NULL;
    if (xTaskCreatePinnedToCoreWithCaps(book_tts_task, "book_tts",
            BOOK_TTS_STACK, job, BOOK_TTS_PRIORITY, &task,
            APP_TASK_CORE_APP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        vSemaphoreDelete(job->done);
        job->done = NULL;
        return false;
    }
    return true;
}

static bool book_tts_finish(book_tts_job_t *job)
{
    if (job == NULL || job->done == NULL) return false;
    xSemaphoreTake(job->done, portMAX_DELAY);
    vSemaphoreDelete(job->done);
    job->done = NULL;
    job->ready = job->result == ESP_OK && job->samples > 0U;
    if (!job->ready && atomic_load_explicit(&s_talk_enabled, memory_order_acquire))
        ESP_LOGW(TAG, "Book TTS synthesis failed (%s)", esp_err_to_name(job->result));
    return job->ready;
}

static void book_tts_cancel(book_tts_job_t *job)
{
    if (job != NULL && job->done != NULL)
        atomic_store_explicit(&job->cancelled, true, memory_order_release);
}

static bool book_tts_play(book_tts_job_t *job)
{
    if (!atomic_load_explicit(&s_talk_enabled, memory_order_acquire)) return true;
    if (!job->ready && !book_tts_finish(job)) return false;
    // A pause during synthesis found no audio to abort; don't start speaking.
    if (book_halt_pending()) return false;
    if (!job->conditioned) {
        if (sanotts_engine_process_pcm(job->pcm, BOOK_TTS_MAX_SAMPLES,
                                       &job->samples) != ESP_OK) return false;
        job->conditioned = true;
    }
    return morse_audio_play_speech_pcm_24k(job->pcm, job->samples) == ESP_OK;
}

static uint32_t book_morse_duration(const char *text, size_t start, size_t end,
                                    uint16_t planning_wpm, void *context)
{
    (void)context;
    uint32_t units = 0;
    for (size_t pos = start; pos < end;) {
        uint32_t cp = 0;
        size_t next = next_codepoint(text, end, pos, &cp);
        if (next <= pos) break;
        pos = next;
        uint32_t encoded_cp = cp < 128U ?
                              (uint32_t)toupper((unsigned char)cp) : cp;
        const char *pattern = app_morse_encode_codepoint(encoded_cp);
        if (pattern != NULL) {
            for (size_t i = 0; pattern[i]; i++) {
                units += pattern[i] == '-' ? 3U : 1U;
                if (pattern[i + 1U]) units++;
            }
            units += 3U;
        } else if (cp == ' ' || cp == '\n') units += 7U;
    }
    return units * (1200U / planning_wpm);
}

static bool book_chunk_is_terminal(size_t start, size_t end)
{
    while (end > start && isspace((unsigned char)s_book.text[end - 1U])) end--;
    while (end > start && (s_book.text[end - 1U] == '"' ||
                           s_book.text[end - 1U] == '\'' ||
                           s_book.text[end - 1U] == ')' ||
                           (unsigned char)s_book.text[end - 1U] >= 0x80U)) end--;
    return end > start && (s_book.text[end - 1U] == '.' ||
                           s_book.text[end - 1U] == '!' ||
                           s_book.text[end - 1U] == '?');
}

static bool book_play_range(size_t start, size_t end, uint32_t generation)
{
    while (s_book.cursor < end && s_book.cursor < s_book.length) {
        size_t next;
        uint32_t cp;
        next = next_codepoint(s_book.text, s_book.length, s_book.cursor, &cp);
        if (next <= s_book.cursor) break;
        app_settings_t settings;
        app_settings_get(&settings);
        uint32_t dit_ms = app_settings_dit_ms(&settings.speed);
        uint32_t encoded_cp = cp < 128U ?
                              (uint32_t)toupper((unsigned char)cp) : cp;
        const char *pattern = app_morse_encode_codepoint(encoded_cp);
        if (pattern != NULL) {
            post_state_for_cursor(NULL, s_book.cursor, (uint32_t)next);
            if (!play_pattern(pattern, dit_ms, generation)) return false;
            s_book.cursor = (uint32_t)next;
            if (!play_delay(false, dit_ms * 3U, generation)) return false;
        } else if (cp == ' ' || cp == '\n') {
            s_book.cursor = (uint32_t)next;
            if (!play_delay(false, dit_ms * 7U, generation)) return false;
            post_state(NULL);
        } else {
            s_book.cursor = (uint32_t)next;
            post_state(NULL);
        }
    }
    return s_book.cursor >= end && s_book.cursor <= s_book.length &&
           s_book.generation == generation && !book_stop_pending();
}

/* Start synthesizing the speech for [start, end) when speech is on. */
static bool book_start_speech(book_tts_job_t *job, size_t start, size_t end,
                              uint32_t generation, int16_t *pcm)
{
    if (!atomic_load_explicit(&s_talk_enabled, memory_order_acquire) ||
        sanotts_engine_init() != ESP_OK) return false;
    char text[BOOK_TTS_MAX_TEXT];
    size_t length = end - start;
    if (length >= sizeof(text)) length = sizeof(text) - 1U;
    memcpy(text, s_book.text + start, length);
    text[length] = '\0';
    return book_tts_start(job, pcm, text, book_chunk_is_terminal(start, end),
                          generation);
}

static bool book_play_chunk(uint32_t generation, int16_t *pcm)
{
    size_t start = s_book.cursor;
    while (start < s_book.length &&
           (s_book.text[start] == ' ' || s_book.text[start] == '\n')) start++;
    if (start >= s_book.length) {
        s_book.cursor = (uint32_t)s_book.length;
        return true;
    }
    s_book.cursor = (uint32_t)start;
    app_settings_t settings;
    app_settings_get(&settings);
    size_t end = receive_book_chunk_end(s_book.text, s_book.length, start,
                                        settings.speed.char_wpm,
                                        book_morse_duration, NULL);
    if (end <= start) return false;

    book_tts_job_t job = {0};
    bool tts = book_start_speech(&job, start, end, generation, pcm);

    if (!book_play_range(start, end, generation)) {
        book_tts_cancel(&job);
        if (job.done != NULL) (void)book_tts_finish(&job);
        return false;
    }
    s_book.cursor = (uint32_t)end;
    if (tts && atomic_load_explicit(&s_talk_enabled, memory_order_acquire)) {
        bool spoke = book_tts_play(&job);
        if (!spoke && book_halt_pending()) {
            // A pause or seek cut the speech short (or came during synthesis);
            // it did not fail. The Morse is complete, so the cursor stays at
            // the chunk end and a resume speaks the chunk again.
            book_tts_cancel(&job);
            if (job.done != NULL) (void)book_tts_finish(&job);
            book_keep_unspoken(start, end, job.ready ? job.samples : 0U,
                               job.conditioned);
            return false;
        }
        if (!spoke) ESP_LOGW(TAG, "Book TTS unavailable; continuing after Morse");
    }
    if (job.done != NULL) (void)book_tts_finish(&job);
    return true;
}

/* Speak the chunk whose speech a pause cut short, when playback resumes at
 * its end. Returns true when it used this turn of the playback loop. */
static bool book_replay_unspoken(uint32_t generation, int16_t *pcm)
{
    if (!s_book.unspoken) return false;
    if (s_book.cursor != s_book.unspoken_end ||
        !atomic_load_explicit(&s_talk_enabled, memory_order_acquire) ||
        pcm == NULL || s_book.unspoken_end <= s_book.unspoken_start) {
        book_forget_unspoken();
        return false;
    }
    book_tts_job_t job = {0};
    if (s_book.unspoken_samples > 0U) {
        // Replay the kept audio from its start; a few words repeat.
        job.pcm = pcm;
        job.samples = s_book.unspoken_samples;
        job.ready = true;
        job.conditioned = s_book.unspoken_conditioned;
    } else if (!book_start_speech(&job, s_book.unspoken_start,
                                  s_book.unspoken_end, generation, pcm)) {
        book_forget_unspoken();
        return false;
    }
    bool spoke = book_tts_play(&job);
    book_tts_cancel(&job);
    if (job.done != NULL) (void)book_tts_finish(&job);
    if (!spoke && book_halt_pending()) {
        // Cut short again: keep it, and its audio, for the next resume.
        book_keep_unspoken(s_book.unspoken_start, s_book.unspoken_end,
                           job.ready ? job.samples : 0U, job.conditioned);
        return true;
    }
    book_forget_unspoken();
    return true;
}

static __attribute__((unused)) void play_next_legacy(void)
{
    if (!s_book.loaded || !s_book.playing || s_book.cursor >= s_book.length) {
        s_book.playing = false;
        if (s_book.loaded && s_book.cursor >= s_book.length) persist_position();
        post_state(NULL);
        return;
    }
    uint32_t generation = s_book.generation;
    size_t next;
    uint32_t cp;
    next = next_codepoint(s_book.text, s_book.length, s_book.cursor, &cp);

    app_settings_t settings;
    app_settings_get(&settings);
    uint32_t dit_ms = app_settings_dit_ms(&settings.speed);
    uint32_t encoded_cp = cp < 128U ?
                          (uint32_t)toupper((unsigned char)cp) : cp;
    const char *pattern = app_morse_encode_codepoint(encoded_cp);
    if (pattern != NULL) {
        // Publish the character immediately before its first element starts.
        // Keep s_book.cursor at the last fully completed character so aborts
        // and persistence never checkpoint a partially sent character.
        post_state_for_cursor(NULL, s_book.cursor, (uint32_t)next);
        if (!play_pattern(pattern, dit_ms, generation)) return;
        s_book.cursor = (uint32_t)next;
        (void)play_delay(false, dit_ms * 3U, generation);
    } else if (cp == ' ' || cp == '\n') {
        do {
            s_book.cursor = (uint32_t)next;
            if (next >= s_book.length) break;
            next = next_codepoint(s_book.text, s_book.length, next, &cp);
        } while (cp == ' ' || cp == '\n');
        post_state(NULL);
        (void)play_delay(false, dit_ms * 7U, generation);
    } else {
        s_book.cursor = (uint32_t)next;
        post_state(NULL);
    }
    if (xTaskGetTickCount() - s_book.last_checkpoint >=
        pdMS_TO_TICKS(BOOK_CHECKPOINT_MS)) {
        persist_position();
    }
}

static void play_next(void)
{
    if (!s_book.loaded || !s_book.playing ||
        (s_book.cursor >= s_book.length && !book_has_unspoken())) {
        s_book.playing = false;
        if (s_book.loaded && s_book.cursor >= s_book.length) persist_position();
        post_state(NULL);
        return;
    }
    if (atomic_load_explicit(&s_talk_enabled, memory_order_acquire) &&
        s_book_tts_pcm == NULL) {
        s_book_tts_pcm = heap_caps_malloc(
            BOOK_TTS_MAX_SAMPLES * sizeof(int16_t),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_book_tts_pcm == NULL)
            ESP_LOGW(TAG, "Book TTS buffer unavailable; continuing Morse-only");
    }
    uint32_t generation = s_book.generation;
    if (book_replay_unspoken(generation, s_book_tts_pcm)) return;
    if (!book_play_chunk(generation, s_book_tts_pcm)) return;
    if (xTaskGetTickCount() - s_book.last_checkpoint >=
        pdMS_TO_TICKS(BOOK_CHECKPOINT_MS)) {
        persist_position();
    }
}

static void process_command(const book_cmd_t *cmd)
{
    switch (cmd->type) {
    case BOOK_CMD_OPEN:
        handle_open(cmd);
        break;
    case BOOK_CMD_OPEN_LAST:
        if (s_book.loaded) {
            s_book.playing = false;
            book_forget_unspoken();
            s_book.cursor = resume_cursor_for(s_book.cursor);
            if (memcmp(&s_book.layout, &cmd->layout,
                       sizeof(s_book.layout)) != 0) {
                esp_err_t ret = rebuild_page_index(&cmd->layout);
                if (ret != ESP_OK) {
                    post_state(load_error_text(ret));
                    break;
                }
            }
            s_book.peek_line = -1;
            atomic_store_explicit(&s_active, true, memory_order_release);
            post_state(NULL);
        } else {
            book_cmd_t open_cmd = *cmd;
            open_cmd.type = BOOK_CMD_OPEN;
            esp_err_t ret = load_last_book_path(open_cmd.path,
                                                sizeof(open_cmd.path));
            if (ret == ESP_OK) {
                handle_open(&open_cmd);
            } else if (ret != ESP_ERR_NVS_NOT_FOUND) {
                s_book.generation++;
                post_state("LAST BOOK COULD NOT BE RESTORED");
            }
        }
        break;
    case BOOK_CMD_PLAY:
        if (s_book.loaded &&
            (s_book.cursor < s_book.length || book_has_unspoken())) {
            s_book.playing = true;
            post_state(NULL);
        }
        break;
    case BOOK_CMD_PAUSE:
        if (s_book.loaded) {
            s_book.playing = false;
            (void)morse_audio_abort();
            s_book.generation++;
            persist_position();
            post_state(NULL);
        }
        break;
    case BOOK_CMD_STOP:
        s_book.playing = false;
        (void)morse_audio_abort();
        s_book.generation++;
        persist_position();
        atomic_store_explicit(&s_active, false, memory_order_release);
        post_state(NULL);
        break;
    case BOOK_CMD_PAGE_DELTA:
        if (s_book.loaded) {
            int64_t page = (int64_t)page_for_cursor(&s_book, s_book.cursor) +
                           cmd->value;
            if (page < 0) page = 0;
            if (page >= s_book.page_count) page = s_book.page_count - 1U;
            seek_to(s_book.pages[page], true, true);
        }
        break;
    case BOOK_CMD_PEEK_PAGE_DELTA:
        if (s_book.loaded) {
            uint32_t playback_page =
                page_for_cursor(&s_book, s_book.cursor);
            uint32_t viewed_line = s_book.peek_line >= 0 ?
                                   (uint32_t)s_book.peek_line :
                                   playback_page * s_book.layout.rows;
            int64_t page =
                (int64_t)page_for_cursor(&s_book,
                                         cursor_for_line(&s_book,
                                                         viewed_line));
            page += cmd->value;
            if (page < 0) page = 0;
            if (page >= s_book.page_count) page = s_book.page_count - 1U;
            s_book.peek_line = (uint32_t)page == playback_page ?
                               -1 :
                               (int32_t)((uint32_t)page *
                                         s_book.layout.rows);
            post_state(NULL);
        }
        break;
    case BOOK_CMD_PEEK_LINE_ABSOLUTE:
        if (s_book.loaded) {
            uint32_t line = cmd->value <= 1 ? 0U :
                            (uint32_t)cmd->value - 1U;
            if (line >= s_book.line_count) line = s_book.line_count - 1U;
            uint32_t playback_line =
                line_for_cursor(&s_book, s_book.cursor);
            s_book.peek_line = line == playback_line ?
                               -1 : (int32_t)line;
            post_state(NULL);
        }
        break;
    case BOOK_CMD_WORD_DELTA:
        if (s_book.loaded) {
            seek_to(cmd->value < 0 ? seek_backward_word(s_book.cursor) :
                                     seek_forward_word(s_book.cursor),
                    true, true);
        }
        break;
    case BOOK_CMD_PAGE_ABSOLUTE:
        if (s_book.loaded) {
            uint32_t page = cmd->value <= 1 ? 0U : (uint32_t)cmd->value - 1U;
            if (page >= s_book.page_count) page = s_book.page_count - 1U;
            seek_to(s_book.pages[page], true, false);
        }
        break;
    case BOOK_CMD_CHECKPOINT:
        persist_position();
        break;
    }
}

static void receive_book_task(void *arg)
{
    book_cmd_t initial = *(const book_cmd_t *)arg;
    s_worker_stop_generation = initial.stop_generation;
    s_worker_halt_generation =
        atomic_load_explicit(&s_halt_generation, memory_order_acquire);
    if (!book_stop_pending()) process_command(&initial);
    book_cmd_t cmd;
    for (;;) {
        if (book_stop_pending()) {
            cmd = (book_cmd_t) { .type = BOOK_CMD_STOP };
            process_command(&cmd);
            return;
        }
        // Stop has its own generation latch, independent of queue capacity.
        TickType_t wait = s_book.playing ? 0 : pdMS_TO_TICKS(20);
        if (xQueueReceive(s_queue, &cmd, wait) == pdTRUE) {
            // Every halt raised so far is queued behind or with this command
            // and is handled by the drain below.
            s_worker_halt_generation =
                atomic_load_explicit(&s_halt_generation, memory_order_acquire);
            if (book_stop_pending()) continue;
            process_command(&cmd);
            if (cmd.type == BOOK_CMD_STOP) return;
            while (xQueueReceive(s_queue, &cmd, 0) == pdTRUE) {
                if (book_stop_pending()) break;
                process_command(&cmd);
                if (cmd.type == BOOK_CMD_STOP) return;
            }
        } else if (s_book.playing && !book_stop_pending()) {
            play_next();
        }
    }
}

static esp_err_t enqueue(const book_cmd_t *cmd)
{
    if (s_queue == NULL || cmd == NULL) return ESP_ERR_INVALID_STATE;
    if (xQueueSend(s_queue, cmd, 0) != pdTRUE) return ESP_ERR_TIMEOUT;
    return ESP_OK;
}

esp_err_t receive_book_init(void)
{
    if (s_queue == NULL) {
        s_queue = xQueueCreateWithCaps(BOOK_COMMAND_QUEUE_LEN, sizeof(book_cmd_t),
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_queue == NULL) s_queue = xQueueCreate(BOOK_COMMAND_QUEUE_LEN,
                                                    sizeof(book_cmd_t));
        if (s_queue == NULL) return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

// Posts a start failure without touching the worker-owned book state, so the
// screen shows an error instead of staying empty.
static void post_start_error(const char *error)
{
    ui_receive_book_state_t *state = ui_receive_book_state_acquire();
    if (state == NULL) return;
    state->generation = s_book.generation;
    snprintf(state->error, sizeof(state->error), "%s", error);
    ui_event_t event = {
        .type = UI_EVENT_RECEIVE_BOOK_STATE,
        .data.receive_book = state,
    };
    if (ui_event_post(&event) != ESP_OK) ui_receive_book_state_release(state);
}

// The previous activity's worker can need more than 2 s to stop, for example
// while Receive Words finishes a spoken word (issue #65).
static esp_err_t start_worker(const book_cmd_t *cmd)
{
    esp_err_t ret = activity_worker_wait_idle(pdMS_TO_TICKS(BOOK_START_WAIT_MS));
    if (ret == ESP_OK) {
        xQueueReset(s_queue);
        s_start_command = *cmd;
        ret = activity_worker_start(receive_book_task, &s_start_command,
                                    pdMS_TO_TICKS(BOOK_START_WAIT_MS));
    }
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Receive Book could not start: previous activity is still stopping (%s)",
                 esp_err_to_name(ret));
        post_start_error("BOOK COULD NOT START");
    }
    return ret;
}

esp_err_t receive_book_open(const char *path,
                            const ui_receive_book_layout_t *layout)
{
    if (path == NULL || path[0] == '\0') return ESP_ERR_INVALID_ARG;
    ESP_RETURN_ON_ERROR(receive_book_init(), TAG, "init failed");
    book_cmd_t cmd = {
        .type = BOOK_CMD_OPEN,
        .stop_generation = atomic_load_explicit(&s_stop_generation, memory_order_acquire),
        .layout = normalized_layout(layout),
    };
    snprintf(cmd.path, sizeof(cmd.path), "%s", path);
    return start_worker(&cmd);
}

esp_err_t receive_book_reopen_last(const ui_receive_book_layout_t *layout)
{
    ESP_RETURN_ON_ERROR(receive_book_init(), TAG, "init failed");
    book_cmd_t cmd = {
        .type = BOOK_CMD_OPEN_LAST,
        .stop_generation = atomic_load_explicit(&s_stop_generation, memory_order_acquire),
        .layout = normalized_layout(layout),
    };
    return start_worker(&cmd);
}

void receive_book_stop(void)
{
    atomic_fetch_add_explicit(&s_stop_generation, 1U, memory_order_release);
    if (s_queue != NULL) xQueueReset(s_queue);
    (void)morse_audio_abort();
}

/* Pause and the seeks raise the halt latch and queue their command before
 * they abort the audio. The worker reads its queue when its audio call
 * returns, so the command is already there; aborting first let it play on
 * for up to a whole chunk. */
void receive_book_set_playing(bool playing)
{
    book_cmd_t cmd = { .type = playing ? BOOK_CMD_PLAY : BOOK_CMD_PAUSE };
    if (!playing) book_request_halt();
    (void)enqueue(&cmd);
    if (!playing) (void)morse_audio_abort();
}

void receive_book_set_talk_enabled(bool enabled)
{
    atomic_store_explicit(&s_talk_enabled, enabled, memory_order_release);
}

bool receive_book_talk_enabled(void)
{
    return atomic_load_explicit(&s_talk_enabled, memory_order_acquire);
}

void receive_book_seek_page_delta(int32_t delta)
{
    book_cmd_t cmd = { .type = BOOK_CMD_PAGE_DELTA, .value = delta };
    book_request_halt();
    (void)enqueue(&cmd);
    (void)morse_audio_abort();
}

void receive_book_peek_page_delta(int32_t delta)
{
    book_cmd_t cmd = { .type = BOOK_CMD_PEEK_PAGE_DELTA, .value = delta };
    (void)enqueue(&cmd);
}

void receive_book_seek_word_delta(int32_t delta)
{
    book_cmd_t cmd = { .type = BOOK_CMD_WORD_DELTA, .value = delta };
    book_request_halt();
    (void)enqueue(&cmd);
    (void)morse_audio_abort();
}

void receive_book_seek_page(uint32_t page)
{
    book_cmd_t cmd = { .type = BOOK_CMD_PAGE_ABSOLUTE, .value = (int32_t)page };
    book_request_halt();
    (void)enqueue(&cmd);
    (void)morse_audio_abort();
}

void receive_book_peek_line(uint32_t line)
{
    book_cmd_t cmd = {
        .type = BOOK_CMD_PEEK_LINE_ABSOLUTE,
        .value = (int32_t)line,
    };
    (void)enqueue(&cmd);
}

void receive_book_checkpoint(void)
{
    book_cmd_t cmd = { .type = BOOK_CMD_CHECKPOINT };
    (void)enqueue(&cmd);
}

bool receive_book_active(void)
{
    return atomic_load_explicit(&s_active, memory_order_acquire);
}
