// The names of all files and folders on the local drives, kept up to date. Needs no administrator rights.
#pragma once
#include "host.h"

enum { IS_FOLDER = 1, IS_GONE = 2, IS_BACKGROUND = 4, IS_ROOT = 8 };

// Lists the folders in `roots` (ended by NULL) in the background and follows their changes.
void index_start(const wchar_t *const *roots);
// Every fixed drive.
void index_start_drives(void);
bool index_busy(void);
uint32_t index_count(void);
// The entry of a folder, or -1 when it is not listed.
int64_t index_folder(const wchar_t *path);
// The best `cap` entries whose names contain all `words` (UTF-8, lower case, separated by spaces), best first.
// `below`: only what is in the subfolders of this entry; -1 for everything.
int index_find(int64_t below, const char *words, uint32_t *out, int cap);
// The full path of an entry; 0 when it is gone. `*flags` gets IS_*.
int index_path(uint32_t id, wchar_t *out, int cap, uint8_t *flags);
