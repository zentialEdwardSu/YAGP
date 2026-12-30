/* Group lifecycle, compose import, rollback atomicity, and template tests. */
#include "app.h"
#include "compose.h"
#include "group.h"
#include "overlay.h"
#include "test_framework.h"

App g_app;

/* ---- controllable overlay/app stubs --------------------------------------- */

static int s_fail_create_at = -1;
static int s_create_calls;
static bool s_fail_bind;
static int s_announce_added;
static int s_announce_removed;
static int s_visibility_refreshes;
static int s_scripts_started;
static int s_app_changes;

static void reset_world(void)
{
    while (g_app.overlays) {
        Overlay *next = g_app.overlays->next;
        overlay_destroy(g_app.overlays);
        g_app.overlays = next;
    }
    while (g_app.groups) {
        group_destroy(g_app.groups);
    }
    memset(&g_app, 0, sizeof(g_app));
    s_fail_create_at = -1;
    s_create_calls = 0;
    s_fail_bind = false;
    s_announce_added = 0;
    s_announce_removed = 0;
    s_visibility_refreshes = 0;
    s_scripts_started = 0;
    s_app_changes = 0;
}

uint64_t app_uid_alloc(void)
{
    return ++g_app.next_uid;
}
void app_changed(void)
{
    ++s_app_changes;
}
void overlay_refresh_visibility(Overlay *o)
{
    (void)o;
    ++s_visibility_refreshes;
}
void overlay_refresh_hook(void) {}
void overlay_announce(Overlay *o, bool added)
{
    (void)o;
    if (added)
        ++s_announce_added;
    else
        ++s_announce_removed;
}
void overlay_start_script(Overlay *o)
{
    if (!o->leader && !o->hidden && o->script_spec && *o->script_spec) ++s_scripts_started;
}
void overlay_destroy(Overlay *o)
{
    if (!o) return;
    free(o->script_spec);
    free(o->path);
    free(o);
}
void app_remove_overlay(Overlay *o)
{
    Group *g = o ? o->group : NULL;
    for (Overlay **p = &g_app.overlays; *p; p = &(*p)->next) {
        if (*p == o) {
            *p = o->next;
            overlay_destroy(o);
            break;
        }
    }
    group_after_member_removed(g);
}
Overlay *overlay_create(const OverlayConfig *cfg, bool use_position, int cascade)
{
    if (s_fail_create_at >= 0 && s_create_calls == s_fail_create_at) {
        ++s_create_calls;
        return NULL;
    }
    ++s_create_calls;
    Overlay *o = (Overlay *)calloc(1, sizeof(*o));
    if (!o) return NULL;
    o->id = ++g_app.next_overlay_id;
    o->path = _wcsdup(cfg->path ? cfg->path : L"");
    o->script_spec = _wcsdup(cfg->script ? cfg->script : L"");
    o->scale_pct = cfg->scale_pct;
    o->paused = cfg->paused;
    o->topmost = cfg->topmost;
    o->locked = cfg->locked;
    o->clickthrough = cfg->clickthrough;
    o->hidden = cfg->hidden;
    o->flip_x = use_position;
    o->win_x = cascade;
    o->key_enabled = cfg->key_enabled;
    o->key_rgb = cfg->key_rgb;
    o->key_tolerance = cfg->key_tolerance;
    return o;
}
bool overlay_bind_leader(Overlay *follower, Overlay *leader, wchar_t *err, size_t cap)
{
    if (s_fail_bind) {
        if (err && cap) wcsncpy_s(err, cap, L"stub bind error", _TRUNCATE);
        return false;
    }
    if (!follower || !leader || follower == leader || follower->leader) return false;
    follower->leader = leader;
    return true;
}

/* ---- tests ---------------------------------------------------------------- */

static wchar_t s_dir[MAX_PATH * 2];

static void make_group_dir(const wchar_t *sub, wchar_t *out, size_t cap)
{
    test_join_path(out, cap, s_dir, sub);
    CreateDirectoryW(out, NULL);
    wchar_t p[MAX_PATH * 2];
    const wchar_t *files[] = {L"leader.gif", L"leader.lua", L"follower.png", L"bad.txt"};
    for (size_t i = 0; i < ARRAYSIZE(files); ++i) {
        test_join_path(p, ARRAYSIZE(p), out, files[i]);
        test_write_text(p, wcsstr(files[i], L".lua") ? "-- lua\n" : "GIF89a");
    }
}

static void test_compose_import_and_lifecycle(void)
{
    reset_world();
    wchar_t gdir[MAX_PATH * 2], compose[MAX_PATH * 2], bad[MAX_PATH * 2];
    make_group_dir(L"demo", gdir, ARRAYSIZE(gdir));
    test_join_path(compose, ARRAYSIZE(compose), gdir, L"yagp.compose");
    test_join_path(bad, ARRAYSIZE(bad), gdir, L"bad.txt");
    test_write_text(compose, "version: 1\n"
                             "name: compose-demo\n"
                             "members:\n"
                             "  - media: leader.gif\n"
                             "    script: leader.lua\n"
                             "    position: [10, 20]\n"
                             "    scale: 125\n"
                             "    topmost: true\n"
                             "  - media: follower.png\n"
                             "    leader: leader.gif\n"
                             "    locked: true\n");

    wchar_t err[512];
    CHECK(group_import_compose(compose, err, ARRAYSIZE(err)), "import succeeds: %ls", err);
    CHECK(g_app.groups != NULL && group_member_count(g_app.groups) == 2, "group has 2 members");
    CHECK(s_announce_added == 2, "announced 2 visible members");
    CHECK(s_scripts_started == 1, "started only leader script (not follower)");

    Overlay *leader = g_app.overlays;
    Overlay *follower = leader ? leader->next : NULL;
    CHECK(leader && follower, "two overlays linked");
    if (leader && follower) {
        CHECK(leader->scale_pct == 125 && leader->topmost && leader->flip_x && leader->win_x == 0,
              "leader attributes and cascade");
        CHECK(follower->leader == leader && follower->locked, "follower bound and locked");
    }

    /* Duplicate folder and non-compose extensions rejected. */
    CHECK(!group_import_compose(compose, err, ARRAYSIZE(err)), "duplicate folder rejected");
    CHECK(!group_import_compose(bad, err, ARRAYSIZE(err)), "non-compose rejected");

    /* Hide/show toggles visibility refresh for every member. */
    Group *g = g_app.groups;
    s_visibility_refreshes = 0;
    group_set_hidden(g, true);
    CHECK(g->hidden && s_visibility_refreshes == 2, "group_set_hidden refreshes all members");
    group_set_hidden(g, true);
    CHECK(s_visibility_refreshes == 2, "redundant hide is a no-op");

    /* Removing members individually auto-destroys group when the last one leaves. */
    app_remove_overlay(follower);
    CHECK(g_app.groups == g && group_member_count(g) == 1, "group survives with 1 member");
    app_remove_overlay(leader);
    CHECK(g_app.groups == NULL && g_app.overlays == NULL, "empty group auto-destroyed");
}

static void test_rollback_atomicity(void)
{
    reset_world();
    wchar_t gdir[MAX_PATH * 2], compose[MAX_PATH * 2];
    make_group_dir(L"rollback", gdir, ARRAYSIZE(gdir));
    test_join_path(compose, ARRAYSIZE(compose), gdir, L"yagp.compose");
    test_write_text(compose, "version: 1\n"
                             "name: rb\n"
                             "members:\n"
                             "  - media: leader.gif\n"
                             "    script: leader.lua\n"
                             "  - media: follower.png\n"
                             "    leader: leader.gif\n");

    /* Case 1: second overlay creation fails -> zero leftover overlays/groups, zero peer_added leaked. */
    s_fail_create_at = 1;
    wchar_t err[512];
    CHECK(!group_import_compose(compose, err, ARRAYSIZE(err)), "import fails when member 2 fails");
    CHECK(g_app.groups == NULL && g_app.overlays == NULL, "rollback left no group or overlay");
    CHECK(s_announce_added == 0, "rollback leaked no peer_added events (got %d)", s_announce_added);

    /* Case 2: leader bind fails -> zero leftover overlays/groups, zero peer_added leaked. */
    reset_world();
    s_fail_bind = true;
    CHECK(!group_import_compose(compose, err, ARRAYSIZE(err)), "import fails when bind fails");
    CHECK(g_app.groups == NULL && g_app.overlays == NULL, "bind rollback left no state");
    CHECK(s_announce_added == 0, "bind rollback leaked no peer_added events");
}

static void test_unique_names_and_group_remove(void)
{
    reset_world();
    wchar_t g1[MAX_PATH * 2], g2[MAX_PATH * 2], c1[MAX_PATH * 2], c2[MAX_PATH * 2];
    make_group_dir(L"dup1", g1, ARRAYSIZE(g1));
    make_group_dir(L"dup2", g2, ARRAYSIZE(g2));
    test_join_path(c1, ARRAYSIZE(c1), g1, L"yagp.compose");
    test_join_path(c2, ARRAYSIZE(c2), g2, L"yagp.compose");
    const char *yaml = "version: 1\nname: same\nmembers:\n  - media: leader.gif\n";
    test_write_text(c1, yaml);
    test_write_text(c2, yaml);

    wchar_t err[512];
    CHECK(group_import_compose(c1, err, ARRAYSIZE(err)), "import 1");
    CHECK(group_import_compose(c2, err, ARRAYSIZE(err)), "import 2");
    CHECK(g_app.groups && g_app.groups->next, "two groups exist");
    if (g_app.groups && g_app.groups->next) {
        CHECK_WCS_EQ(g_app.groups->name, L"same", "first group name");
        CHECK_WCS_EQ(g_app.groups->next->name, L"same (2)", "second group deduplicated");
        group_remove(g_app.groups);
        CHECK(g_app.groups != NULL && g_app.groups->next == NULL, "group_remove deleted first group");
        CHECK(group_member_count(g_app.groups) == 1, "second group intact");
    }
    reset_world();
}

static void test_template_creation(void)
{
    wchar_t tdir[MAX_PATH * 2], tpl[MAX_PATH * 2], bad[MAX_PATH * 2], pet[MAX_PATH * 2];
    test_join_path(tdir, ARRAYSIZE(tdir), s_dir, L"tpl");
    CreateDirectoryW(tdir, NULL);
    test_join_path(tpl, ARRAYSIZE(tpl), tdir, L"generated.compose");
    test_join_path(bad, ARRAYSIZE(bad), tdir, L"bad.txt");

    wchar_t err[512];
    CHECK(!group_create_template(bad, err, ARRAYSIZE(err)), "rejects non-.compose extension");
    CHECK(group_create_template(tpl, err, ARRAYSIZE(err)), "creates template: %ls", err);

    test_join_path(pet, ARRAYSIZE(pet), tdir, L"pet.gif");
    test_write_text(pet, "GIF89a");
    test_join_path(pet, ARRAYSIZE(pet), tdir, L"pet.lua");
    test_write_text(pet, "-- test\n");

    ComposeDoc doc;
    CHECK(compose_parse_file(tpl, &doc, err, ARRAYSIZE(err)), "generated template parses: %ls", err);
    if (doc.count == 1) CHECK_WCS_EQ(doc.name, L"my-group", "template default group name");
    compose_free(&doc);
}

int main(void)
{
    CHECK(test_make_temp_dir(L"group", s_dir, ARRAYSIZE(s_dir)), "create temp dir");
    RUN_TEST(test_compose_import_and_lifecycle);
    RUN_TEST(test_rollback_atomicity);
    RUN_TEST(test_unique_names_and_group_remove);
    RUN_TEST(test_template_creation);
    reset_world();
    test_remove_dir_recursive(s_dir);
    return test_finish("test_group");
}
