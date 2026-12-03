#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Returns whether a directory entry belongs in a user-facing storage list.
// This policy never removes or blocks low-level access to the entry.
bool storage_entry_visible(const char *name, bool at_sd_root);

#ifdef __cplusplus
}
#endif
