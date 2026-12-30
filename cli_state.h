#pragma once
#include <stdint.h>
#include <wchar.h>
#include <stdbool.h>
bool cli_legacy_startup(const wchar_t *current, const wchar_t *entry);
const char *cli_read_state(void *unused, uint64_t id, const char *key);
int cli_write_state(void *unused, uint64_t id, const char *key, const char *value);
