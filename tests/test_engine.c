/* Identical ABI tests for an installed-style static archive and the DLL. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "yagp.h"

#define CHECK(x)                                                                                                       \
    do {                                                                                                               \
        if (!(x)) {                                                                                                    \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                            \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)
#define OK(x) CHECK((x) == YAGP_OK)
#define SOURCE(s) L"" YAGP_SOURCE_DIR "/" s

static DWORD owner;
static int seq, writes, logs, collisions, separations, samples;
static uint64_t last_contact;

static void diagnostic(void *user, const char *level, const char *message)
{
    (void)user;
    CHECK(GetCurrentThreadId() == owner && level && message);
    ++logs;
}
static uint64_t pet, storage_id;
static int entries;
static uint64_t runtime_id;
static Yagp *callback_engine;

static void notify(void *ctx, const wchar_t *title, const wchar_t *text)
{
    (void)ctx;
    fwprintf(stdout, L"%ls %ls\n", title, text);
}

static const char *read_state(void *ctx, uint64_t id, const char *key)
{
    (void)ctx;
    if (!storage_id) storage_id = id;
    CHECK(id == storage_id && strcmp(key, "count") == 0);
    return "previous";
}

static int write_state(void *ctx, uint64_t id, const char *key, const char *value)
{
    (void)ctx;
    if (!strcmp(key, "entered")) {
        runtime_id = strtoull(value, NULL, 10);
        if (callback_engine) CHECK(yagp_update(callback_engine) == YAGP_BUSY);
        return ++entries == 1;
    }
    if (!strcmp(key, "geometry")) {
        ++samples;
        return 1;
    }
    if (!strcmp(key, "contact")) {
        if (!strcmp(value, "begin")) {
            CHECK(last_contact != id);
            last_contact = id;
            ++collisions;
        } else
            ++separations;
        return 1;
    }
    CHECK(id == storage_id && strcmp(key, "count") == 0 && strcmp(value, "next") == 0);
    ++writes;
    return 1;
}

typedef struct Item {
    int order, runs, done, released;
    YagpResult result, submitted;
    struct Item *nested;
} Item;

static void release(void *user)
{
    Item *i = user;
    CHECK(GetCurrentThreadId() == owner && !i->released++);
}

static YagpResult run(Yagp *e, void *user)
{
    Item *i = user;
    CHECK(yagp_check_access(e) && !i->runs++);
    if (i->order > 0) CHECK(++seq == i->order);
    if (i->nested) {
        YagpTask task = {run, i->nested, release};
        OK(yagp_post(e, task));
        CHECK(yagp_update(e) == YAGP_BUSY && yagp_destroy(e) == YAGP_BUSY);
    }
    if (i->order == -1) OK(yagp_request_stop(e));
    return i->result;
}

static void done(void *user, YagpResult result)
{
    Item *i = user;
    CHECK(GetCurrentThreadId() == owner && !i->done++ && !i->released);
    i->result = result;
}

typedef struct Producer {
    Yagp *e;
    Item *items;
    int count;
} Producer;

static DWORD WINAPI produce(void *arg)
{
    Producer *p = arg;
    CHECK(!yagp_check_access(p->e));
    CHECK(yagp_update(p->e) == YAGP_WRONG_THREAD);
    CHECK(yagp_set_state(p->e, "test", "fail") == YAGP_WRONG_THREAD);
    for (int i = 0; i < p->count; ++i) {
        Item *item = &p->items[i];
        YagpTask task = {run, item, release};
        item->submitted = yagp_invoke_async(p->e, task, done);
        if ((i & 31) == 0) SwitchToThread();
    }
    return 0;
}

static void join(HANDLE worker)
{
    CHECK(WaitForSingleObject(worker, 5000) == WAIT_OBJECT_0);
    CloseHandle(worker);
}

static void dispatch(Yagp *e)
{
    Item a = {0}, b = {0}, c = {0}, rejected = {0};
    a.order = 1;
    b.order = 2;
    b.result = YAGP_FAILED;
    c.order = 3;
    a.nested = &c;
    Producer p = {e, &a, 1};
    HANDLE worker = CreateThread(NULL, 0, produce, &p, 0, NULL);
    CHECK(WaitForSingleObject(yagp_wake_handle(e), 2000) == WAIT_OBJECT_0);
    join(worker);
    CHECK(yagp_next_timeout(e) == 0);
    YagpTask task = {run, &b, release};
    OK(yagp_invoke_async(e, task, done));
    task.user = &rejected;
    CHECK(yagp_invoke_async(e, task, done) == YAGP_FULL);
    CHECK(!seq);
    OK(yagp_update(e));
    CHECK(seq == 2 && a.done && a.released && a.result == YAGP_OK);
    CHECK(b.done && b.released && b.result == YAGP_FAILED && !c.runs);
    CHECK(yagp_next_timeout(e) == 0);
    OK(yagp_update(e));
    CHECK(seq == 3 && c.released && !c.done && !rejected.released && !rejected.done);
}

static Yagp *capture_engine;
static int nested_updates, sentinel_calls;
static uint64_t capture_id;

static YagpResult sentinel(Yagp *e, void *unused)
{
    (void)unused;
    CHECK(yagp_check_access(e));
    ++sentinel_calls;
    return YAGP_OK;
}

static LRESULT CALLBACK capture_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CAPTURECHANGED && capture_engine) {
        ++nested_updates;
        CHECK(yagp_update(capture_engine) == YAGP_BUSY);
        CHECK(yagp_remove(capture_engine, capture_id) == YAGP_BUSY);
        CHECK(yagp_stop(capture_engine) == YAGP_BUSY);
        CHECK(yagp_destroy(capture_engine) == YAGP_BUSY);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void lifecycle(Yagp *e)
{
    size_t n;
    YagpCharacter info;
    uint64_t id;
    OK(yagp_load_file(e, SOURCE("example/legacy-demo/main.gif"), SOURCE("tests/lifecycle.lua"), &id));
    CHECK(entries == 1 && runtime_id == id);
    OK(yagp_list(e, &info, 1, &n));
    CHECK(n == 1 && !info.hidden && !info.script_failed && info.clickthrough);
    OK(yagp_set_visible(e, id, 0));
    OK(yagp_set_script(e, id, NULL));
    OK(yagp_set_visible(e, id, 1));
    OK(yagp_list(e, &info, 1, &n));
    CHECK(!info.clickthrough && !info.script_failed);
    CHECK(yagp_preview(e, id, "walk") == YAGP_FAILED);
    OK(yagp_set_visible(e, id, 0));
    callback_engine = e;
    YagpAsset source;
    OK(yagp_read_file(SOURCE("tests/lifecycle.lua"), &source));
    OK(yagp_set_script(e, id, &source));
    yagp_free_asset(&source);
    CHECK(entries == 1);
    OK(yagp_set_visible(e, id, 1));
    CHECK(entries == 2);
    OK(yagp_reload(e, id));
    CHECK(entries == 3);
    callback_engine = NULL;
    OK(yagp_set_script(e, id, NULL));

    WNDCLASSW wc = {0};
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"YAGP.TestCapture";
    wc.lpfnWndProc = capture_proc;
    CHECK(RegisterClassW(&wc));
    HWND host =
        CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, wc.hInstance, NULL);
    CHECK(host && !GetCapture());
    YagpTask task = {sentinel, NULL, NULL};
    OK(yagp_post(e, task));
    SetCapture(host);
    capture_engine = e;
    capture_id = id;
    SendMessageW(info.window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
    capture_engine = NULL;
    ReleaseCapture();
    CHECK(nested_updates == 1 && !sentinel_calls && yagp_next_timeout(e) == 0);
    OK(yagp_update(e));
    CHECK(sentinel_calls == 1);
    DestroyWindow(host);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    OK(yagp_remove(e, id));
}

static void characters(Yagp *e)
{
    YagpCharacter info;
    size_t count;
    char status[] = "running";
    OK(yagp_set_state(e, "build.status", status));
    status[0] = 'x';
    OK(yagp_load_file(e, SOURCE("example/legacy-demo/main.gif"), SOURCE("tests/embedded.lua"), &pet));
    OK(yagp_list(e, &info, 1, &count));
    CHECK(count == 1 && info.id == pet && !info.script_failed && info.hitbox[2] > 0);
    DWORD pid;
    CHECK(GetWindowThreadProcessId(info.window, &pid) == owner && pid == GetCurrentProcessId());
    OK(yagp_reload(e, pet));
    OK(yagp_set_state(e, "build.status", "finished"));
    OK(yagp_emit(e, "build.finished", "ok"));
    CHECK(writes == 1);
    OK(yagp_set_visible(e, pet, 0));
    OK(yagp_emit(e, "build.finished", "ok"));
    CHECK(writes == 1);
    OK(yagp_set_visible(e, pet, 1));
    OK(yagp_set_clickthrough(e, pet, 1));
    OK(yagp_set_state(e, "build.status", "running"));
    OK(yagp_preview(e, pet, "walk"));
    OK(yagp_set_paused(e, pet, 1));
    OK(yagp_list(e, &info, 1, &count));
    CHECK(info.paused && logs);
    YagpAsset image;
    OK(yagp_read_file(SOURCE("example/image/pet.png"), &image));
    OK(yagp_replace(e, pet, &image));
    yagp_free_asset(&image);
    OK(yagp_list(e, &info, 1, &count));
    CHECK(!info.script_failed && !info.paused && info.clickthrough);
    CHECK(yagp_set_paused(e, pet, 1) == YAGP_INVALID);
    CHECK(yagp_preview(e, pet, NULL) == YAGP_INVALID);
    CHECK(yagp_replace(e, pet, NULL) == YAGP_INVALID);
    YagpAsset bad = {"error()", 7, L"bad.lua", NULL};
    CHECK(yagp_set_script(e, pet, &bad) == YAGP_FAILED);
    OK(yagp_list(e, &info, 1, &count));
    CHECK(info.script_failed);
    YagpAsset preset = {NULL, 0, L"builtin:patrol", NULL};
    OK(yagp_set_script(e, pet, &preset));
    OK(yagp_remove(e, pet));
    CHECK(!IsWindow(info.window) && yagp_remove(e, pet) == YAGP_NOT_FOUND);
    OK(yagp_load_compose_file(e, SOURCE("example/group/yagp.compose")));
    OK(yagp_list(e, NULL, 0, &count));
    CHECK(count == 2 && yagp_list(e, &info, 1, &count) == YAGP_FULL);
    OK(yagp_load_compose_file(e, SOURCE("example/group/yagp.compose")));
    YagpCharacter copies[4];
    OK(yagp_list(e, copies, 4, &count));
    CHECK(count == 4 && copies[0].id != copies[2].id && copies[1].id != copies[3].id);
    OK(yagp_update(e));
}

static void idle_contacts(Yagp *e)
{
    uint64_t a, b;
    OK(yagp_load_file(e, SOURCE("example/image/pet.png"), SOURCE("tests/idle.lua"), &a));
    OK(yagp_load_file(e, SOURCE("example/image/pet.png"), SOURCE("tests/idle.lua"), &b));
    CHECK(a != b && yagp_next_timeout(e) == 0);
    OK(yagp_update(e));
    CHECK(collisions == 2 && !separations);
    CHECK(yagp_next_timeout(e) == UINT32_MAX);
    OK(yagp_set_visible(e, a, 0));
    CHECK(yagp_next_timeout(e) == 0);
    OK(yagp_update(e));
    CHECK(separations == 1); /* The hidden script receives nothing. */
    OK(yagp_remove(e, a));
    OK(yagp_remove(e, b));
}

static void geometry(Yagp *e)
{
    /* An almost transparent ordinary top-level test window. No user app is changed. */
    HWND probe = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, L"STATIC", L"", WS_POPUP, 80, 80,
                                 140, 80, NULL, NULL, GetModuleHandleW(NULL), NULL);
    CHECK(probe && SetLayeredWindowAttributes(probe, 0, 1, LWA_ALPHA));
    ShowWindow(probe, SW_SHOWNOACTIVATE);
    char id[32];
    sprintf_s(id, sizeof(id), "%llu", (unsigned long long)(uintptr_t)probe);
    OK(yagp_set_state(e, "probe", id));
    OK(yagp_set_state(e, "x", "80"));
    uint64_t a;
    OK(yagp_load_file(e, SOURCE("example/image/pet.png"), SOURCE("tests/geometry.lua"), &a));
    OK(yagp_update(e));
    CHECK(samples == 1);
    OK(yagp_set_state(e, "x", "100"));
    CHECK(SetWindowPos(probe, NULL, 100, 80, 140, 80, SWP_NOZORDER | SWP_NOACTIVATE));
    Sleep(85);
    OK(yagp_update(e));
    CHECK(samples == 2);
    OK(yagp_remove(e, a));
    DestroyWindow(probe);
}

static void stop_during_batch(Yagp *e)
{
    Item a = {0}, b = {0};
    a.order = -1;
    YagpTask task = {run, &a, release};
    OK(yagp_invoke_async(e, task, done));
    task.user = &b;
    OK(yagp_invoke_async(e, task, done));
    CHECK(yagp_update(e) == YAGP_CLOSED);
    CHECK(a.done && a.result == YAGP_OK && a.released);
    CHECK(b.done && b.result == YAGP_CANCELLED && !b.runs && b.released);
    CHECK(yagp_post(e, task) == YAGP_CLOSED);
    CHECK(WaitForSingleObject(yagp_wake_handle(e), 10) == WAIT_TIMEOUT);
    OK(yagp_destroy(e));
}

static void repeated_batches(void)
{
    Yagp *e;
    YagpOptions opt = {0};
    opt.queue_limit = 128;
    seq = 0;
    OK(yagp_create(&opt, &e));
    for (int round = 0; round < 100; ++round) {
        Item items[128] = {0};
        int start = seq;
        for (int i = 0; i < 128; ++i) {
            items[i].order = start + i + 1;
            YagpTask task = {run, &items[i], release};
            OK(yagp_invoke_async(e, task, done));
        }
        for (int i = 1; i <= 2; ++i) {
            CHECK(yagp_next_timeout(e) == 0);
            OK(yagp_update(e));
            CHECK(seq == start + i * 64);
        }
        CHECK(yagp_next_timeout(e) == UINT32_MAX);
        for (int i = 0; i < 128; ++i) {
            Item *t = &items[i];
            CHECK(t->runs == 1 && t->done == 1 && t->released == 1 && t->result == YAGP_OK);
        }
    }
    OK(yagp_destroy(e));
}

typedef struct Record {
    uint64_t storage, runtime;
    char name[80];
} Record;

typedef struct Store {
    Yagp *engine;
    Record rows[8];
    int used, hits, members, disabled, collide;
} Store;

static Record *record(Store *store, uint64_t id)
{
    CHECK(id && GetCurrentThreadId() == owner);
    for (int i = 0; i < store->used; ++i)
        if (store->rows[i].storage == id) return &store->rows[i];
    CHECK(store->used < 8);
    Record *row = &store->rows[store->used++];
    row->storage = id;
    return row;
}

static const char *identity_read(void *ctx, uint64_t id, const char *key)
{
    Store *store = ctx;
    CHECK(!strcmp(key, "name"));
    Record *row = record(store, id);
    if (!*row->name) return NULL;
    ++store->hits;
    return row->name;
}

static int identity_write(void *ctx, uint64_t id, const char *key, const char *value)
{
    Record *row = record(ctx, id);
    if (!strcmp(key, "runtime"))
        row->runtime = strtoull(value, NULL, 10);
    else {
        CHECK(!strcmp(key, "name") && *value);
        CHECK(!strcpy_s(row->name, sizeof(row->name), value));
    }
    return 1;
}

static uint64_t identity_resolver(void *ctx, const wchar_t *package, const wchar_t *image)
{
    Store *store = ctx;
    CHECK(GetCurrentThreadId() == owner && yagp_destroy(store->engine) == YAGP_BUSY);
    if (store->disabled) return 0;
    if (package) {
        CHECK(!wcscmp(package, L"group"));
        ++store->members;
        return store->collide || wcsstr(image, L"pet1.gif") ? 101 : 102;
    }
    return wcsstr(image, L"pet.png") ? 11 : 12;
}

static void identity(void)
{
    Store store = {0};
    YagpOptions opt = {&store, NULL, identity_read, identity_write, NULL, 0, NULL};
    const wchar_t *images[] = {SOURCE("example/image/pet.png"), SOURCE("example/image/photo.jpg")};
    const wchar_t *script = SOURCE("tests/identity.lua");
    uint64_t id;
    size_t n;
    YagpCharacter items[4];
    /* The same runtime ID in a new engine must not read the previous pet's state. */
    for (int i = 0; i < 2; ++i) {
        OK(yagp_create(&opt, &store.engine));
        OK(yagp_load_file(store.engine, images[i], script, &id));
        CHECK(store.used == i + 1 && !store.hits && *store.rows[i].name && store.rows[i].runtime == id);
        OK(yagp_destroy(store.engine));
    }
    CHECK(store.rows[0].storage != store.rows[1].storage);

    for (int pass = 0; pass < 2; ++pass) {
        OK(yagp_create(&opt, &store.engine));
        Yagp *e = store.engine;
        OK(yagp_set_storage_resolver(e, identity_resolver));
        for (int i = 0; i < 2; ++i) {
            int index = i ^ pass;
            OK(yagp_load_file(e, images[index], script, &id));
            Record *row = record(&store, 11 + index);
            CHECK(row->runtime == id && *row->name);
            CHECK(store.hits == (pass ? i + 1 : 0));
        }
        CHECK(yagp_load_file(e, images[0], script, NULL) == YAGP_FAILED);
        OK(yagp_list(e, items, 4, &n));
        CHECK(n == 2 && !items[0].script_failed && !items[1].script_failed);
        if (pass) {
            store.collide = 1;
            CHECK(yagp_load_compose_file(e, SOURCE("example/group/yagp.compose")) == YAGP_FAILED);
            OK(yagp_list(e, items, 4, &n));
            CHECK(n == 2 && store.members == 2);
            store.collide = 0;
            OK(yagp_load_compose_file(e, SOURCE("example/group/yagp.compose")));
            CHECK(store.members == 4);
            OK(yagp_list(e, items, 4, &n));
            CHECK(n == 4);
            for (int i = 2; i < 4; ++i) {
                YagpAsset source;
                OK(yagp_read_file(script, &source));
                OK(yagp_set_script(e, items[i].id, &source));
                yagp_free_asset(&source);
                CHECK(record(&store, 99 + i)->runtime == items[i].id);
            }
            store.disabled = 1;
            OK(yagp_load_file(e, images[0], SOURCE("tests/no_storage.lua"), &id));
            OK(yagp_reload(e, id));
            CHECK(store.used == 6);
            OK(yagp_set_storage_resolver(e, NULL));
            OK(yagp_load_file(e, images[0], script, &id));
            CHECK(store.used == 7 && store.rows[6].runtime == id);
        }
        OK(yagp_destroy(e));
    }
}

/* A complete 1x1 GIF. No path, helper or file is involved in this test. */
static const unsigned char pixel[] = {'G', 'I', 'F', '8', '9', 'a', 1, 0, 1, 0, 128, 0, 0, 0,  0, 0, 255, 255,
                                      255, 44,  0,   0,   0,   0,   1, 0, 1, 0, 0,   2, 2, 68, 1, 0, 59};

static void memory_objects(void)
{
    Yagp *e;
    OK(yagp_create(NULL, &e));
    YagpCharacter info[2];
    size_t n;
    uint64_t id;
    unsigned char image[sizeof(pixel)], walk[sizeof(pixel)];
    memcpy(image, pixel, sizeof(pixel));
    memcpy(walk, pixel, sizeof(pixel));
    wchar_t name[] = L"memory.gif", clip_name[] = L"moves/walk.gif";
    char lua[] = "assert(yagp.name=='memory.gif')\n"
                 "assert(yagp.clip('step','moves/walk.gif'))\n"
                 "assert(not yagp.clip('missing','missing.gif'))\n"
                 "yagp.set_clickthrough(true)";
    YagpAsset clips[] = {{walk, sizeof(walk), clip_name, NULL}, {walk, sizeof(walk), L"MOVES\\walk.gif", NULL}};
    YagpCharacterData data = {{image, sizeof(image), name, NULL}, {lua, sizeof(lua) - 1, NULL, NULL}, clips, 2};
    CHECK(yagp_load(e, NULL, &id) == YAGP_INVALID);
    CHECK(yagp_load(e, &data, &id) == YAGP_INVALID); /* Duplicate keys. */
    data.clip_count = 1;
    OK(yagp_load(e, &data, &id));
    memset(image, 0, sizeof(image));
    memset(walk, 0, sizeof(walk));
    memset(lua, 0, sizeof(lua));
    name[0] = clip_name[0] = 0;
    OK(yagp_list(e, info, 2, &n));
    CHECK(n == 1 && info[0].id == id && !info[0].script_failed && info[0].clickthrough);
    OK(yagp_set_visible(e, id, 0));
    OK(yagp_set_visible(e, id, 1));
    OK(yagp_reload(e, id));
    OK(yagp_preview(e, id, "step"));
    OK(yagp_update(e));
    YagpAsset bad = {"bad", 3, NULL, NULL};
    CHECK(yagp_replace(e, id, &bad) == YAGP_FAILED);
    OK(yagp_reload(e, id));
    OK(yagp_remove(e, id));

    YagpMember members[2] = {0};
    char leader[] = "assert(#yagp.followers()==1)";
    char follower[] = "yagp.set_clickthrough(true)";
    YagpAsset gif = {pixel, sizeof(pixel), NULL, NULL};
    members[0].character.image = members[1].character.image = gif;
    members[0].character.script.data = leader;
    members[0].character.script.size = sizeof(leader) - 1;
    members[1].character.script.data = follower;
    members[1].character.script.size = sizeof(follower) - 1;
    members[0].has_position = 1;
    members[0].x = 123;
    members[0].y = 150;
    members[0].scale_pct = 200;
    YagpComposeData group = {L"memory", members, 2};
    members[1].leader = 3;
    CHECK(yagp_load_compose(e, &group) == YAGP_INVALID);
    members[1].leader = 2;
    CHECK(yagp_load_compose(e, &group) == YAGP_INVALID);
    members[1].leader = 1;
    members[0].leader = 2;
    CHECK(yagp_load_compose(e, &group) == YAGP_INVALID);
    members[0].leader = 0;
    members[1].character.image = bad;
    CHECK(yagp_load_compose(e, &group) == YAGP_FAILED);
    OK(yagp_list(e, NULL, 0, &n));
    CHECK(!n);
    members[1].character.image = gif;
    OK(yagp_load_compose(e, &group));
    memset(members, 0, sizeof(members));
    memset(follower, 0, sizeof(follower));
    OK(yagp_list(e, info, 2, &n));
    CHECK(n == 2 && info[0].x == 123 && info[0].y == 150 && info[0].width == 2);
    CHECK(!info[0].script_failed && !info[1].clickthrough);
    OK(yagp_remove(e, info[0].id));
    OK(yagp_list(e, info, 2, &n));
    CHECK(n == 1 && !info[0].script_failed && info[0].clickthrough);
    OK(yagp_destroy(e));
}

static void file_objects(void)
{
    YagpComposeData doc;
    YagpAsset missing;
    wchar_t err[256];
    CHECK(yagp_read_file(SOURCE("tests/nonexistent.gif"), &missing) == YAGP_NOT_FOUND);
    CHECK(!missing.data && !missing.file);
    CHECK(yagp_parse_compose(SOURCE("tests/nonexistent.compose"), &doc, err, ARRAYSIZE(err)) == YAGP_FAILED);
    CHECK(*err && !doc.members && !doc.count);
    OK(yagp_parse_compose(SOURCE("example/legacy-demo/desktop.compose"), &doc, err, ARRAYSIZE(err)));
    CHECK(!*err && doc.count == 1 && doc.members[0].topmost && !doc.members[0].leader);
    CHECK(doc.members[0].character.image.size && doc.members[0].character.script.size);
    Yagp *e;
    OK(yagp_create(NULL, &e));
    OK(yagp_load_compose(e, &doc));
    yagp_free_compose(&doc);
    CHECK(!doc.members && !doc.name && !doc.count);
    YagpCharacter info;
    size_t count;
    OK(yagp_list(e, &info, 1, &count));
    CHECK(count == 1 && !info.script_failed);
    OK(yagp_reload(e, info.id));
    OK(yagp_preview(e, info.id, "walk"));
    OK(yagp_destroy(e));
}

static void stress(int stop_early)
{
    enum { THREADS = 4, COUNT = 4096 };
    static Item items[THREADS][COUNT];
    memset(items, 0, sizeof(items));
    Producer producers[THREADS];
    HANDLE threads[THREADS];
    Yagp *e;
    OK(yagp_create(NULL, &e));
    for (int i = 0; i < THREADS; ++i) {
        producers[i].e = e;
        producers[i].items = items[i];
        producers[i].count = COUNT;
        threads[i] = CreateThread(NULL, 0, produce, &producers[i], 0, NULL);
    }
    CHECK(WaitForSingleObject(yagp_wake_handle(e), 2000) == WAIT_OBJECT_0);
    OK(yagp_update(e));
    if (!stop_early) {
        ULONGLONG until = GetTickCount64() + 5000;
        while (WaitForMultipleObjects(THREADS, threads, TRUE, 0) != WAIT_OBJECT_0 || yagp_next_timeout(e) == 0) {
            CHECK(GetTickCount64() < until);
            OK(yagp_update(e));
        }
    }
    OK(yagp_stop(e));
    int accepted = 0, ran = 0;
    for (int i = 0; i < THREADS; ++i) {
        join(threads[i]);
        for (int j = 0; j < COUNT; ++j) {
            Item *t = &items[i][j];
            if (t->submitted == YAGP_OK) {
                CHECK(t->done == 1 && t->released == 1);
                CHECK(t->result == (t->runs ? YAGP_OK : YAGP_CANCELLED));
                ++accepted;
                ran += t->runs;
            } else {
                CHECK(t->submitted == YAGP_FULL || t->submitted == YAGP_CLOSED);
                CHECK(!t->done && !t->runs && !t->released);
            }
        }
    }
    CHECK(accepted >= ran && ran >= 1);
    if (stop_early)
        CHECK(ran <= 64);
    else
        CHECK(accepted == ran && ran > 64);
    CHECK(WaitForSingleObject(yagp_wake_handle(e), 10) == WAIT_TIMEOUT);
    OK(yagp_destroy(e));
}

#ifdef YAGP_STATIC
/* This process has no import of libyagp.dll. Verify real unload/reload
 * including the asynchronous cache and WinRT sample worker. */
static void unload_dll(void)
{
    for (int i = 0; i < 2; ++i) {
        HMODULE dll = LoadLibraryW(L"libyagp.dll");
        CHECK(dll);
        YagpResult (*create)(const YagpOptions *, Yagp **);
        YagpResult (*state)(Yagp *, const char *, const char *);
        YagpResult (*load)(Yagp *, const wchar_t *, const wchar_t *, uint64_t *);
        YagpResult (*destroy)(Yagp *);
        FARPROC fn = GetProcAddress(dll, "yagp_create");
        memcpy(&create, &fn, sizeof(create));
        fn = GetProcAddress(dll, "yagp_set_state");
        memcpy(&state, &fn, sizeof(state));
        fn = GetProcAddress(dll, "yagp_load_file");
        memcpy(&load, &fn, sizeof(load));
        fn = GetProcAddress(dll, "yagp_destroy");
        memcpy(&destroy, &fn, sizeof(destroy));
        CHECK(create && state && load && destroy);
        Yagp *e;
        OK(create(NULL, &e));
        OK(state(e, "build.status", "running"));
        OK(load(e, SOURCE("example/legacy-demo/main.gif"), SOURCE("tests/embedded.lua"), NULL));
        OK(destroy(e));
        CHECK(FreeLibrary(dll));
        CHECK(!GetModuleHandleW(L"libyagp.dll"));
    }
}
#endif

int main(void)
{
    CHECK(yagp_abi_version() == YAGP_ABI_VERSION && YAGP_ABI_VERSION == 2);
#ifdef _WIN64
    CHECK(sizeof(YagpOptions) == 56 && sizeof(YagpCharacter) == 64 && sizeof(YagpTask) == 24);
    CHECK(sizeof(YagpAsset) == 32 && sizeof(YagpCharacterData) == 80 && sizeof(YagpComposeData) == 24 &&
          sizeof(YagpMember) == 136);
#endif
    owner = GetCurrentThreadId();
    Yagp *e, *second;
    YagpOptions opt = {NULL, notify, read_state, write_state, NULL, 2, diagnostic};
    OK(yagp_create(&opt, &e));
    CHECK(yagp_create(NULL, &second) == YAGP_BUSY && !second);
    CHECK(yagp_check_access(e));
    dispatch(e);
    idle_contacts(e);
    geometry(e);
    lifecycle(e);
    characters(e);
    stop_during_batch(e);
    repeated_batches();
    stress(0);
    stress(1);
    identity();
    memory_objects();
    file_objects();
#ifdef YAGP_STATIC
    unload_dll();
#endif
    MSG msg;
    CHECK(!PeekMessageW(&msg, NULL, WM_QUIT, WM_QUIT, PM_NOREMOVE));
    return 0;
}
