/* Config v1/v2/v3/v4 parsing, round-trip, sanitization, and cleanup tests. */
#include "config.h"
#include "cli.h"
#include "cli_state.h"

#include "test_framework.h"

Cli g_cli;

typedef struct Capture {
    OverlayConfig overlays[8];
    wchar_t paths[8][MAX_PATH];
    wchar_t scripts[8][MAX_PATH];
    GroupConfig groups[8];
    wchar_t names[8][128];
    wchar_t folders[8][MAX_PATH];
    int on, gn;
} Capture;

static void copy_w(wchar_t *dst, size_t cap, const wchar_t *src)
{
    wcsncpy_s(dst, cap, src ? src : L"", _TRUNCATE);
}

static void on_overlay(const OverlayConfig *e, void *ctx)
{
    Capture *c = (Capture *)ctx;
    if (c->on >= 8) return;
    int i = c->on++;
    c->overlays[i] = *e;
    copy_w(c->paths[i], MAX_PATH, e->path);
    copy_w(c->scripts[i], MAX_PATH, e->script);
    c->overlays[i].path = c->paths[i];
    c->overlays[i].script = c->scripts[i];
}

static void on_group(const GroupConfig *e, void *ctx)
{
    Capture *c = (Capture *)ctx;
    if (c->gn >= 8) return;
    int i = c->gn++;
    c->groups[i] = *e;
    copy_w(c->names[i], 128, e->name);
    copy_w(c->folders[i], MAX_PATH, e->folder);
    c->groups[i].name = c->names[i];
    c->groups[i].folder = c->folders[i];
}

static wchar_t s_root[MAX_PATH];
static wchar_t s_cfgfile[MAX_PATH];

static void write_cfg_utf8(const char *utf8)
{
    wchar_t cfgdir[MAX_PATH];
    _snwprintf_s(cfgdir, ARRAYSIZE(cfgdir), _TRUNCATE, L"%ls\\YAGP", s_root);
    CreateDirectoryW(cfgdir, NULL);
    CHECK(test_write_text(s_cfgfile, utf8), "write config.txt");
}

static void test_missing_file_is_noop(void)
{
    config_delete_all();
    Capture cap;
    memset(&cap, 0, sizeof(cap));
    config_load(on_overlay, on_group, &cap);
    CHECK(cap.on == 0 && cap.gn == 0, "missing config yields 0 entries");
}

static void test_legacy_v1_v3_and_crlf(void)
{
    /* Mix v1 (7 ints), v3 (10 ints + script), CRLF endings, comments, and corrupt lines. */
    write_cfg_utf8("# legacy config\r\n"
                   "\r\n"
                   "not_a_valid_line\r\n"
                   "10\t20\t75\t2\t0\t1\t0\tC:\\old\\v1.gif\r\n"
                   "100\t-50\t50\t1\t1\t0\t1\t1\t65280\t16\tC:\\pics\\a.gif\tbuiltin:patrol\n");

    Capture cap;
    memset(&cap, 0, sizeof(cap));
    config_load(on_overlay, on_group, &cap);
    CHECK(cap.on == 2 && cap.gn == 0, "loaded 2 legacy overlays (got %d)", cap.on);
    if (cap.on == 2) {
        CHECK(cap.overlays[0].uid == 1 && cap.overlays[0].x == 10 && cap.overlays[0].y == 20 &&
                  cap.overlays[0].scale_pct == 75 && !cap.overlays[0].paused && cap.overlays[0].hidden &&
                  cap.overlays[0].locked,
              "v1 7-field fields");
        CHECK_WCS_EQ(cap.overlays[0].path, L"C:\\old\\v1.gif", "v1 path");
        CHECK_WCS_EQ(cap.overlays[0].script, L"", "v1 empty script");

        CHECK(cap.overlays[1].uid == 2 && cap.overlays[1].x == 100 && cap.overlays[1].y == -50 &&
                  cap.overlays[1].scale_pct == 50 && cap.overlays[1].paused && !cap.overlays[1].hidden &&
                  cap.overlays[1].topmost && cap.overlays[1].clickthrough && cap.overlays[1].key_enabled &&
                  cap.overlays[1].key_rgb == 0x00FF00u && cap.overlays[1].key_tolerance == 16,
              "v3 10-field fields");
        CHECK_WCS_EQ(cap.overlays[1].script, L"builtin:patrol", "v3 script");
    }
}

static void test_v4_roundtrip_unicode_and_sanitization(void)
{
    GroupConfig groups[2];
    memset(groups, 0, sizeof(groups));
    groups[0].uid = 10;
    groups[0].name = L"\x5BA0\x7269\t\x5206\n\x7EC4"; /* Unicode + TAB + LF (must be sanitized) */
    groups[0].folder = L"C:\\pics\\\x5BA0\x7269";
    groups[0].hidden = true;
    groups[1].uid = 20;
    groups[1].name = L"plain";
    groups[1].folder = L"C:\\pics\\plain";
    groups[1].hidden = false;

    OverlayConfig overlays[2];
    memset(overlays, 0, sizeof(overlays));
    overlays[0].uid = 1;
    overlays[0].group_uid = 10;
    overlays[0].path = L"C:\\pics\\\x5BA0\x7269\\a.gif";
    overlays[0].script = L"C:\\pics\\\x5BA0\x7269\\a.lua";
    overlays[0].x = -120;
    overlays[0].y = 340;
    overlays[0].scale_pct = 150;
    overlays[0].topmost = true;

    overlays[1].uid = 2;
    overlays[1].leader_uid = 1;
    overlays[1].group_uid = 10;
    overlays[1].path = L"C:\\pics\\b.png";
    overlays[1].hidden = true;
    overlays[1].locked = true;
    overlays[1].key_enabled = true;
    overlays[1].key_rgb = 0x112233u;
    overlays[1].key_tolerance = 7;

    ConfigSave save = {groups, 2, overlays, 2};
    CHECK(config_save(&save), "v4 save succeeds");

    char *raw = test_read_file(s_cfgfile, NULL);
    CHECK(raw != NULL && strstr(raw, "config v4") != NULL, "v4 header present");
    free(raw);

    Capture cap;
    memset(&cap, 0, sizeof(cap));
    config_load(on_overlay, on_group, &cap);
    CHECK(cap.gn == 2 && cap.on == 2, "round-trip counts (%d groups, %d overlays)", cap.gn, cap.on);
    if (cap.gn == 2) {
        CHECK(cap.groups[0].uid == 10 && cap.groups[0].hidden, "group 0 meta");
        CHECK_WCS_EQ(cap.groups[0].name, L"\x5BA0\x7269 \x5206 \x7EC4", "group 0 name sanitized");
        CHECK_WCS_EQ(cap.groups[0].folder, L"C:\\pics\\\x5BA0\x7269", "group 0 unicode folder");
        CHECK(cap.groups[1].uid == 20 && !cap.groups[1].hidden, "group 1 meta");
    }
    if (cap.on == 2) {
        CHECK(cap.overlays[0].uid == 1 && cap.overlays[0].group_uid == 10 && cap.overlays[0].x == -120 &&
                  cap.overlays[0].y == 340 && cap.overlays[0].scale_pct == 150 && cap.overlays[0].topmost,
              "overlay 0 fields");
        CHECK_WCS_EQ(cap.overlays[0].script, L"C:\\pics\\\x5BA0\x7269\\a.lua", "overlay 0 unicode script");
        CHECK(cap.overlays[1].uid == 2 && cap.overlays[1].leader_uid == 1 && cap.overlays[1].hidden &&
                  cap.overlays[1].locked && cap.overlays[1].key_enabled && cap.overlays[1].key_rgb == 0x112233u &&
                  cap.overlays[1].key_tolerance == 7,
              "overlay 1 fields");
    }

    /* Empty config saves and loads cleanly, then delete_all removes the directory. */
    ConfigSave empty = {NULL, 0, NULL, 0};
    CHECK(config_save(&empty), "empty save succeeds");
    memset(&cap, 0, sizeof(cap));
    config_load(on_overlay, on_group, &cap);
    CHECK(cap.on == 0 && cap.gn == 0, "empty load returns 0");
    CHECK(config_delete_all(), "config_delete_all succeeds");
}

static void test_cli_state(void)
{
    const wchar_t *current = L"\"C:\\My Pets\\yagp_cli.exe\"";
    CHECK(cli_legacy_startup(current, L"\"C:\\My Pets\\YAGP.exe\""), "legacy opt-in recognized");
    CHECK(!cli_legacy_startup(current, L"\"C:\\Other\\yagp.exe\""), "other installation unchanged");
    CHECK(!cli_legacy_startup(current, L"\"C:\\My Pets\\yagp.exe\" -v"), "custom arguments unchanged");
    CHECK(!cli_legacy_startup(current, L""), "no startup opt-in");
    g_cli.persist = true;
    CHECK(cli_write_state(NULL, 100, "mood", "idle"), "first state");
    CHECK(cli_write_state(NULL, 101, "mood", "happy"), "second state");
    CHECK_STR_EQ(cli_read_state(NULL, 100, "mood"), "idle", "same key isolated by character");
    CHECK(!cli_write_state(NULL, 100, "../test", "x"), "key restrictions");
    CHECK(cli_write_state(NULL, 100, "mood", NULL), "delete");
    CHECK(!cli_read_state(NULL, 100, "mood"), "absent after delete");
    CHECK_STR_EQ(cli_read_state(NULL, 101, "mood"), "happy", "other instance preserved");
    g_cli.persist = false;
    CHECK(!cli_write_state(NULL, 101, "mood", "idle"), "persistence disabled");
}

int main(void)
{
    CHECK(test_make_temp_dir(L"config", s_root, ARRAYSIZE(s_root)), "create temp dir");
    if (!*s_root) return 1;
    config_test_set_dir(s_root);
    _snwprintf_s(s_cfgfile, ARRAYSIZE(s_cfgfile), _TRUNCATE, L"%ls\\YAGP\\config.txt", s_root);

    RUN_TEST(test_missing_file_is_noop);
    RUN_TEST(test_legacy_v1_v3_and_crlf);
    RUN_TEST(test_v4_roundtrip_unicode_and_sanitization);
    RUN_TEST(test_cli_state);

    config_delete_all();
    test_remove_dir_recursive(s_root);
    return test_finish("test_config");
}
