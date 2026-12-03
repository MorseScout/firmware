#include "receive_words_lists.h"
#include "storage_entry_policy.h"
#include "esp_log.h"
#include <ctype.h>
#include <dirent.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *TAG = "words_lists";

enum {
    RECEIVE_WORDS_LIST_NAME_MAX = 64,
};

typedef struct {
    char name[RECEIVE_WORDS_LIST_NAME_MAX];
    char filename[RECEIVE_WORDS_LIST_FILENAME_MAX];
    char path[RECEIVE_WORDS_LIST_PATH_MAX];
} receive_words_list_info_t;

static const char *const FALLBACK_LIST_FILENAMES[] = {
    "1-2_Letter_Phrases.txt", "1-3_Letter_Phrases.txt",
    "1-3_Letter_Words.txt", "1-4_Letter_Phrases.txt",
    "1-4_Letter_Words.txt", "1-5_Letter_Phrases.txt",
    "1-5_Letter_Words.txt", "1-6_Letter_Phrases.txt",
    "1-6_Letter_Words.txt", "1-7_Letter_Words.txt",
    "1-8_Letter_Words.txt", "1-9_Letter_Words.txt",
    "2_Letter_Words.txt", "Idioms.txt", "State_Abbreviations.txt",
};

static receive_words_list_info_t s_lists[RECEIVE_WORDS_LISTS_MAX];
static size_t s_list_count;

static bool is_txt_filename(const char *filename)
{
    if (filename == NULL) return false;
    size_t length = strlen(filename);
    return length > 4U && strcasecmp(filename + length - 4U, ".txt") == 0;
}

static bool catalog_has_filename(const char *filename)
{
    for (size_t i = 0; i < s_list_count; i++) {
        if (strcasecmp(s_lists[i].filename, filename) == 0) return true;
    }
    return false;
}

static void format_display_name(char *destination, size_t destination_size,
                                const char *filename)
{
    if (destination == NULL || destination_size == 0U || filename == NULL) return;

    size_t filename_length = strlen(filename);
    size_t stem_length = filename_length >= 4U ? filename_length - 4U : filename_length;
    size_t output = 0U;
    bool capitalize = true;
    bool separator_pending = false;

    for (size_t input = 0U; input < stem_length && output + 1U < destination_size;
         input++) {
        unsigned char character = (unsigned char)filename[input];
        bool numeric_range_hyphen = character == '-' && input > 0U &&
                                    input + 1U < stem_length &&
                                    isdigit((unsigned char)filename[input - 1U]) &&
                                    isdigit((unsigned char)filename[input + 1U]);
        if (numeric_range_hyphen) {
            destination[output++] = '-';
            separator_pending = false;
            continue;
        }
        if (character == '-' || character == '_' || isspace(character)) {
            separator_pending = output > 0U;
            capitalize = true;
            continue;
        }

        if (separator_pending && output + 1U < destination_size) {
            destination[output++] = ' ';
            separator_pending = false;
        }
        destination[output++] = (char)(capitalize ? toupper(character)
                                                  : tolower(character));
        capitalize = false;
    }
    destination[output] = '\0';
}

static void catalog_add(const char *directory, const char *filename)
{
    if (directory == NULL || !is_txt_filename(filename) ||
        strlen(filename) >= RECEIVE_WORDS_LIST_FILENAME_MAX ||
        s_list_count >= RECEIVE_WORDS_LISTS_MAX ||
        catalog_has_filename(filename)) {
        return;
    }

    receive_words_list_info_t *list = &s_lists[s_list_count++];
    strlcpy(list->filename, filename, sizeof(list->filename));
    format_display_name(list->name, sizeof(list->name), filename);
    int written = snprintf(list->path, sizeof(list->path), "%s/%s",
                           directory, filename);
    if (written < 0 || written >= (int)sizeof(list->path)) {
        memset(list, 0, sizeof(*list));
        s_list_count--;
    }
}

static void catalog_scan(const char *directory, bool sd_storage)
{
    DIR *dir = opendir(directory);
    if (dir == NULL) return;

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (!sd_storage || storage_entry_visible(entry->d_name, false)) {
            catalog_add(directory, entry->d_name);
        }
    }
    closedir(dir);
}

static void catalog_scan_root(const char *root)
{
    DIR *dir = opendir(root);
    if (dir == NULL) return;

    const bool sd_storage = strcmp(root, "/sdcard") == 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (sd_storage && !storage_entry_visible(entry->d_name, true)) continue;
        if (strcasecmp(entry->d_name, "lists") != 0) continue;

        char directory[RECEIVE_WORDS_LIST_PATH_MAX];
        int written = snprintf(directory, sizeof(directory), "%s/%s",
                               root, entry->d_name);
        if (written >= 0 && written < (int)sizeof(directory)) {
            catalog_scan(directory, sd_storage);
        }
    }
    closedir(dir);
}

static int compare_lists(const void *left, const void *right)
{
    const receive_words_list_info_t *a = left;
    const receive_words_list_info_t *b = right;
    return strcasecmp(a->name, b->name);
}

esp_err_t receive_words_lists_refresh(void)
{
    memset(s_lists, 0, sizeof(s_lists));
    s_list_count = 0U;
    catalog_scan_root("/spiflash");
    catalog_scan_root("/sdcard");

    if (s_list_count == 0U) {
        for (size_t i = 0;
             i < sizeof(FALLBACK_LIST_FILENAMES) / sizeof(FALLBACK_LIST_FILENAMES[0]);
             i++) {
            catalog_add("/spiflash/lists", FALLBACK_LIST_FILENAMES[i]);
        }
        ESP_LOGW(TAG, "No .txt word lists discovered; using built-in catalog");
    }

    qsort(s_lists, s_list_count, sizeof(s_lists[0]), compare_lists);
    ESP_LOGI(TAG, "Discovered %u Receive Words source lists",
             (unsigned)s_list_count);
    return ESP_OK;
}

size_t receive_words_lists_count(void)
{
    return s_list_count;
}

const char *receive_words_lists_name(size_t index)
{
    return index < s_list_count ? s_lists[index].name : NULL;
}

const char *receive_words_lists_filename(size_t index)
{
    return index < s_list_count ? s_lists[index].filename : NULL;
}

const char *receive_words_lists_path(size_t index)
{
    return index < s_list_count ? s_lists[index].path : NULL;
}
