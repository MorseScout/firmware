#include "storage_entry_policy.h"

#include <stddef.h>

static char ascii_lower(char value)
{
    return value >= 'A' && value <= 'Z' ? (char)(value + ('a' - 'A')) : value;
}

static bool ascii_equal_ignore_case(const char *left, const char *right)
{
    while (*left != '\0' && *right != '\0') {
        if (ascii_lower(*left++) != ascii_lower(*right++)) {
            return false;
        }
    }
    return *left == *right;
}

bool storage_entry_visible(const char *name, bool at_sd_root)
{
    if (name == NULL || name[0] == '\0' || name[0] == '.') {
        return false;
    }

    if (at_sd_root &&
        (ascii_equal_ignore_case(name, "System Volume Information") ||
         ascii_equal_ignore_case(name, "$RECYCLE.BIN"))) {
        return false;
    }

    return true;
}
