#ifndef LIBYAGP_H
#define LIBYAGP_H

/* Windows C ABI. Logical asset names are UTF-16. Event names and values are UTF-8.
 * Static consumers define YAGP_STATIC (set by the CMake target). */
#include <stddef.h>
#include <stdint.h>
#ifdef YAGP_STATIC
#define YAGP_API
#elif defined(YAGP_EXPORTS)
#define YAGP_API __declspec(dllexport)
#else
#define YAGP_API __declspec(dllimport)
#endif
#ifdef __cplusplus
extern "C" {
#endif

/* The v2 layouts below (including array stride) are frozen. Check this
 * before passing structures to a separately distributed DLL. */
#define YAGP_ABI_VERSION 2u
YAGP_API unsigned yagp_abi_version(void);

typedef struct Yagp Yagp;
typedef enum YagpResult {
    YAGP_OK = 0,
    YAGP_INVALID,
    YAGP_WRONG_THREAD,
    YAGP_BUSY,
    YAGP_CLOSED,
    YAGP_FULL,
    YAGP_FAILED,
    YAGP_CANCELLED,
    YAGP_NOT_FOUND
} YagpResult;

/* Notifications run on the owner thread. Do not reenter the engine here.
 * Storage callbacks use a storage ID + UTF-8 key, independent of yagp.id.
 * The default ID is fresh per load. Install a resolver for persistent state.
 * read returns a borrowed string valid until the next call. NULL value deletes. */
typedef struct YagpOptions {
    void *user;
    void (*notify)(void *user, const wchar_t *title, const wchar_t *text);
    const char *(*read)(void *user, uint64_t storage_id, const char *key);
    int (*write)(void *user, uint64_t storage_id, const char *key, const char *value);
    const wchar_t *cache_dir; /* Optional disk cache for file-backed GIFs only. */
    unsigned queue_limit; /* 0 = default */
    void (*log)(void *user, const char *level, const char *message); /* optional owner-thread diagnostics */
} YagpOptions;

typedef struct YagpTask {
    YagpResult (*run)(Yagp *engine, void *user);
    void *user;
    /* Optional. Exactly once on owner thread after completion or cancellation.
     * A rejected submission never transfers ownership or invokes callbacks. */
    void (*release)(void *user);
} YagpTask;
typedef void (*YagpCompletion)(void *user, YagpResult result);

typedef struct YagpCharacter {
    uint64_t id; /* Runtime ID, identical to Lua yagp.id for this engine. */
    void *window; /* borrowed HWND */
    int x, y, width, height;
    int hitbox[4]; /* relative x, y, width, height */
    int hidden, clickthrough, paused, script_failed;
} YagpCharacter;

/* One active desktop engine per linked module. Create on the window thread.
 * Unless marked thread-safe, call only on that thread. Pump Win32 messages,
 * wait for the wake handle or timeout, then call update. No hidden run loop.
 * Synchronous window or host callbacks can reenter the owner thread. While
 * the engine is using a character, owner operations return YAGP_BUSY. Post
 * a deferred task instead. Never destroy an engine from a task or callback. */
YAGP_API YagpResult yagp_create(const YagpOptions *options, Yagp **out);
YAGP_API YagpResult yagp_update(Yagp *engine);
YAGP_API unsigned yagp_next_timeout(Yagp *engine); /* milliseconds, UINT32_MAX = idle */
YAGP_API void *yagp_wake_handle(Yagp *engine); /* borrowed HANDLE, never reset/close */
YAGP_API YagpResult yagp_stop(Yagp *engine); /* cancels pending tasks, joins workers */
/* Stop all callers before destruction. May also stop a running engine. */
YAGP_API YagpResult yagp_destroy(Yagp *engine);

/* Thread-safe while the handle lives. Submissions are always deferred.
 * request_stop closes admission. The owner must still update or stop. */
YAGP_API int yagp_check_access(const Yagp *engine);
YAGP_API YagpResult yagp_post(Yagp *engine, YagpTask task);
YAGP_API YagpResult yagp_invoke_async(Yagp *engine, YagpTask task, YagpCompletion done);
YAGP_API YagpResult yagp_request_stop(Yagp *engine);

/* Owner-thread operations. Setting value to NULL clears the host key.
 * emit delivers synchronously to active scripts. Post a task to do either
 * from a worker. All borrowed input strings need only live for the call. */
YAGP_API YagpResult yagp_set_state(Yagp *engine, const char *name, const char *value);
YAGP_API YagpResult yagp_emit(Yagp *engine, const char *name, const char *data);
/* Encoded GIF/PNG/JPEG or UTF-8 Lua bytes. The engine copies what it needs
 * before returning. name is a logical label, never a filesystem lookup.
 * Image and script names are optional. For a built-in script provide only
 * its name (for example L"builtin:patrol"). Max image 256 MiB, Lua 1 MiB.
 * Initialize structures to zero. Names for image/script are plain labels.
 * Named clips use relative GIF names and accept both slash styles. */
typedef struct YagpFile YagpFile;
typedef struct YagpAsset {
    const void *data;
    size_t size;
    const wchar_t *name;
    YagpFile *file; /* Reserved for library-owned file data. Zero for host data. */
} YagpAsset;

typedef struct YagpCharacterData {
    YagpAsset image;
    YagpAsset script; /* Zero-initialize to omit. */
    const YagpAsset *clips; /* Named GIFs available to Lua yagp.clip(). */
    size_t clip_count; /* Up to 256 resources, resolved on demand. */
} YagpCharacterData;

typedef struct YagpMember {
    YagpCharacterData character;
    int has_position, x, y; /* Screen pixels, otherwise center automatically. */
    int scale_pct; /* 0 = 100, otherwise 5..250 */
    int paused, hidden, topmost, locked, clickthrough;
    int key_enabled;
    uint32_t key_rgb;
    int key_tolerance;
    unsigned leader; /* 0 = independent, 1..count = member number. No chains. */
} YagpMember;

typedef struct YagpComposeData {
    const wchar_t *name; /* Optional logical group name. */
    const YagpMember *members;
    size_t count; /* 1..128. Members are created together or rolled back. */
} YagpComposeData;

/* Optional file adapters. No engine or UI thread is needed to read/parse.
 * On success release each result once, even if the load fails. Members and
 * assets of a parsed group belong to that group. Only file-backed images
 * can resolve additional GIFs from the image directory. Files are read as
 * snapshots. Re-read and set the script to pick up edits. error is optional
 * (NULL, 0), capacity is in wchar_t units. */
YAGP_API YagpResult yagp_read_file(const wchar_t *path, YagpAsset *out);
YAGP_API void yagp_free_asset(YagpAsset *asset);
YAGP_API YagpResult yagp_parse_compose(const wchar_t *path, YagpComposeData *out, wchar_t *error, size_t capacity);
YAGP_API void yagp_free_compose(YagpComposeData *compose);

/* Optional, applies to subsequent loads. Called once per character before
 * its first script, on the owner thread. package and image are logical names.
 * package is NULL for a single image.
 * Return a stable nonzero storage ID unique to this instance, or 0 to opt out.
 * A duplicate nonzero ID fails the load. Pass NULL to restore automatic IDs.
 * Do not reenter the engine here. */
typedef uint64_t (*YagpStorageResolver)(void *user, const wchar_t *package, const wchar_t *image);
YAGP_API YagpResult yagp_set_storage_resolver(Yagp *engine, YagpStorageResolver resolver);
YAGP_API YagpResult yagp_load(Yagp *engine, const YagpCharacterData *character, uint64_t *id);
YAGP_API YagpResult yagp_load_compose(Yagp *engine, const YagpComposeData *compose);
/* Owner-thread shortcuts for the same read, load, release sequence.
 * script may be NULL, a Lua filename or a built-in name. */
YAGP_API YagpResult yagp_load_file(Yagp *engine, const wchar_t *image, const wchar_t *script, uint64_t *id);
YAGP_API YagpResult yagp_load_compose_file(Yagp *engine, const wchar_t *path);
YAGP_API YagpResult yagp_list(Yagp *engine, YagpCharacter *items, size_t capacity, size_t *count);
YAGP_API YagpResult yagp_remove(Yagp *engine, uint64_t id);
YAGP_API YagpResult yagp_set_visible(Yagp *engine, uint64_t id, int visible);
YAGP_API YagpResult yagp_set_paused(Yagp *engine, uint64_t id, int paused);
YAGP_API YagpResult yagp_set_clickthrough(Yagp *engine, uint64_t id, int enabled);
/* NULL unbinds the script. Reload uses the retained source. */
YAGP_API YagpResult yagp_set_script(Yagp *engine, uint64_t id, const YagpAsset *script);
YAGP_API YagpResult yagp_reload(Yagp *engine, uint64_t id);
YAGP_API YagpResult yagp_preview(Yagp *engine, uint64_t id, const char *clip);
YAGP_API YagpResult yagp_replace(Yagp *engine, uint64_t id, const YagpAsset *image);

#ifdef __cplusplus
}
#endif
#endif
