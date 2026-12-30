/* Comprehensive parser, validation, and security tests for compose.c. */
#include "compose.h"
#include "test_framework.h"

static wchar_t s_dir[MAX_PATH * 2];

static void setup_fixture(void)
{
    CHECK(test_make_temp_dir(L"compose", s_dir, ARRAYSIZE(s_dir)), "create temp dir");
    wchar_t p[MAX_PATH * 2];
    const wchar_t *files[] = {
        L"leader.gif", L"follower.png", L"third.gif", L"solo.gif",
        L"leader.lua", L"follower.lua", L"solo.lua",  L"note.txt",
    };
    for (size_t i = 0; i < ARRAYSIZE(files); ++i) {
        test_join_path(p, ARRAYSIZE(p), s_dir, files[i]);
        test_write_text(p, wcsstr(files[i], L".lua") ? "-- lua\n" : "GIF89a");
    }
}

static bool parse_yaml(const char *yaml, ComposeDoc *doc, wchar_t *err, size_t cap)
{
    if (err && cap) err[0] = 0;
    wchar_t path[MAX_PATH * 2];
    test_join_path(path, ARRAYSIZE(path), s_dir, L"yagp.compose");
    if (!test_write_text(path, yaml)) return false;
    return compose_parse_file(path, doc, err, cap);
}

static void test_valid_manifest_and_shorthand_hex(void)
{
    ComposeDoc doc;
    wchar_t err[512];
    bool ok = parse_yaml("version: 1\n"
                         "name: sample-group\n"
                         "members:\n"
                         "  - media: leader.gif\n"
                         "    script: leader.lua\n"
                         "    position: [120, -40]\n"
                         "    scale: 125\n"
                         "    paused: true\n"
                         "    hidden: true\n"
                         "    topmost: true\n"
                         "    locked: true\n"
                         "    clickthrough: true\n"
                         "    key:\n"
                         "      enabled: true\n"
                         "      color: '#112233'\n"
                         "      tolerance: 7\n"
                         "  - media: follower.png\n"
                         "    leader: leader.gif\n"
                         "    key:\n"
                         "      enabled: true\n"
                         "      color: '#0f8'\n"
                         "      tolerance: 0\n",
                         &doc, err, ARRAYSIZE(err));
    CHECK(ok, "valid compose parses: %ls", err);
    if (ok) {
        CHECK_WCS_EQ(doc.name, L"sample-group", "group name");
        CHECK(doc.count == 2, "member count");
        const ComposeMember *m0 = &doc.members[0];
        const ComposeMember *m1 = &doc.members[1];
        CHECK(m0->has_position && m0->x == 120 && m0->y == -40, "position parsed");
        CHECK(m0->scale_pct == 125, "scale parsed");
        CHECK(m0->paused && m0->hidden && m0->topmost && m0->locked && m0->clickthrough, "all flags");
        CHECK(m0->key_enabled && m0->key_rgb == 0x112233u && m0->key_tolerance == 7, "6-digit hex key");
        CHECK(m0->leader_index == -1, "leader has no leader");
        CHECK(m1->leader_index == 0, "follower points to leader");
        CHECK(m1->key_enabled && m1->key_rgb == 0x00FF88u && m1->key_tolerance == 0, "3-digit hex key");
        CHECK(!m1->has_position && m1->scale_pct == 100, "defaults applied");
    }
    compose_free(&doc);
}

static void test_checked_in_sample(void)
{
#ifdef YAGP_SOURCE_DIR
    wchar_t sample[MAX_PATH * 2], dst[MAX_PATH * 2];
    _snwprintf_s(sample, ARRAYSIZE(sample), _TRUNCATE, L"%hs\\example\\yagp.compose.sample", YAGP_SOURCE_DIR);
    test_join_path(dst, ARRAYSIZE(dst), s_dir, L"sample.compose");
    CHECK(CopyFileW(sample, dst, FALSE) != 0, "copy example/yagp.compose.sample");
    ComposeDoc doc;
    wchar_t err[512];
    CHECK(compose_parse_file(dst, &doc, err, ARRAYSIZE(err)), "sample compose parses: %ls", err);
    CHECK(doc.count == 3 && doc.members[1].leader_index == 0, "sample members and leader");
    compose_free(&doc);
#endif
}

static void test_validation_errors(void)
{
    static const struct {
        const char *label;
        const char *yaml;
        const wchar_t *err_hint;
    } cases[] = {
        {"not a mapping", "- a\n- b\n", L"mapping"},
        {"missing version", "members:\n  - media: leader.gif\n", L"version"},
        {"non-int version preserves int error", "version: abc\nmembers:\n  - media: leader.gif\n", L"integer"},
        {"wrong version", "version: 2\nmembers:\n  - media: leader.gif\n", L"version"},
        {"unknown root key", "version: 1\nextra: 1\nmembers:\n  - media: leader.gif\n", L"unknown"},
        {"duplicate root key", "version: 1\nname: a\nname: b\nmembers:\n  - media: leader.gif\n", L"duplicate"},
        {"non-scalar key", "[1, 2]: x\n", L"string"},
        {"empty members", "version: 1\nmembers: []\n", L"empty"},
        {"still paused rejected", "version: 1\nmembers:\n  - media: follower.png\n    paused: true\n", L"paused"},
        {"non-lua script", "version: 1\nmembers:\n  - media: leader.gif\n    script: note.txt\n", L".lua"},
        {"missing script file", "version: 1\nmembers:\n  - media: leader.gif\n    script: missing.lua\n", L"exist"},
        {"missing media file", "version: 1\nmembers:\n  - media: missing.gif\n", L"exist"},
        {"bad bool value", "version: 1\nmembers:\n  - media: leader.gif\n    topmost: yes\n", L"true or false"},
        {"scale below min", "version: 1\nmembers:\n  - media: leader.gif\n    scale: 4\n", L"scale"},
        {"scale above max", "version: 1\nmembers:\n  - media: leader.gif\n    scale: 251\n", L"scale"},
        {"position overflow", "version: 1\nmembers:\n  - media: leader.gif\n    position: [9999999999999, 0]\n",
         L"range"},
        {"position bad arity", "version: 1\nmembers:\n  - media: leader.gif\n    position: [1]\n", L"position"},
        {"tolerance > 255", "version: 1\nmembers:\n  - media: leader.gif\n    key:\n      tolerance: 256\n",
         L"tolerance"},
        {"hex trailing junk", "version: 1\nmembers:\n  - media: leader.gif\n    key:\n      color: '#12345z'\n",
         L"color"},
        {"hex negative sign", "version: 1\nmembers:\n  - media: leader.gif\n    key:\n      color: '#-12345'\n",
         L"color"},
        {"hex short junk", "version: 1\nmembers:\n  - media: leader.gif\n    key:\n      color: '#12z'\n", L"color"},
        {"hex missing hash", "version: 1\nmembers:\n  - media: leader.gif\n    key:\n      color: '112233'\n",
         L"color"},
        {"duplicate media", "version: 1\nmembers:\n  - media: leader.gif\n  - media: leader.gif\n", L"duplicate"},
        {"self leader", "version: 1\nmembers:\n  - media: leader.gif\n    leader: leader.gif\n", L"itself"},
        {"missing leader", "version: 1\nmembers:\n  - media: follower.png\n    leader: leader.gif\n", L"not listed"},
        {"two-level leader chain",
         "version: 1\nmembers:\n  - media: leader.gif\n  - media: follower.png\n    leader: leader.gif\n"
         "  - media: third.gif\n    leader: follower.png\n",
         L"one leader/follower level"},
    };

    for (size_t i = 0; i < ARRAYSIZE(cases); ++i) {
        ComposeDoc doc;
        wchar_t err[512];
        bool ok = parse_yaml(cases[i].yaml, &doc, err, ARRAYSIZE(err));
        CHECK(!ok, "%s should fail", cases[i].label);
        CHECK(err[0] != 0, "%s produced an error message", cases[i].label);
        if (cases[i].err_hint) {
            CHECK(wcsstr(err, cases[i].err_hint) != NULL, "%s error '%ls' missing '%ls'", cases[i].label, err,
                  cases[i].err_hint);
        }
        compose_free(&doc);
    }
}

static void test_path_security(void)
{
    static const char *const bad_paths[] = {
        "../escape.gif", "..\\escape.gif", "/abs.gif", "\\abs.gif", "C:\\Windows\\win.ini", "leader.gif:stream", ".",
    };
    for (size_t i = 0; i < ARRAYSIZE(bad_paths); ++i) {
        char yaml[256];
        _snprintf_s(yaml, sizeof(yaml), _TRUNCATE, "version: 1\nmembers:\n  - media: '%s'\n", bad_paths[i]);
        ComposeDoc doc;
        wchar_t err[512];
        CHECK(!parse_yaml(yaml, &doc, err, ARRAYSIZE(err)), "rejected unsafe path '%s'", bad_paths[i]);
        compose_free(&doc);
    }
}

int main(void)
{
    setup_fixture();
    RUN_TEST(test_valid_manifest_and_shorthand_hex);
    RUN_TEST(test_checked_in_sample);
    RUN_TEST(test_validation_errors);
    RUN_TEST(test_path_security);
    test_remove_dir_recursive(s_dir);
    return test_finish("test_compose");
}
