#pragma once
#include <stdint.h>
#include <stdbool.h>
struct lua_State;
void desktop_register(struct lua_State *L, void *ctx);
int64_t desktop_deadline(void);
void desktop_update(void);
void desktop_shutdown(void);
const char *app_host_state(const char *name);
const char *app_read_state(void *ctx, const char *key);
bool app_write_state(void *ctx, const char *key, const char *value);
