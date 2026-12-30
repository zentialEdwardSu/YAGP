/* Use real Win32 menus and overlays. Only the modal UI and file picker are stubbed. */
#include "test_framework.h"
#include "cli.h"
#include "overlay.h"
#include "yagp.h"

static Yagp *engine;
static uint64_t pet;
static int picks;

UINT app_track_menu(HMENU menu, int x, int y)
{
    (void)x;
    (void)y;
    CHECK(GetMenuState(menu, OVERLAY_CMD_REPLACE, MF_BYCOMMAND) != UINT_MAX, "replace entry");
    CHECK(yagp_remove(engine, pet) == YAGP_OK, "remove during the modal loop");
    return OVERLAY_CMD_REPLACE;
}

void app_pick_files(PickKind kind, Overlay *target)
{
    CHECK(kind == PICK_REPLACE && target == overlay_find(pet), "replace target");
    ++picks;
}

void app_new_script(Overlay *target, const wchar_t *resource, const wchar_t *name)
{
    (void)target;
    (void)resource;
    (void)name;
    CHECK(false, "unexpected script picker");
}

bool app_prompt_scale(int *pct, void (*preview)(int, void *), void *ctx)
{
    *pct = 50;
    preview(*pct, ctx);
    return true;
}

bool app_prompt_color_key(uint32_t *rgb, int *tolerance)
{
    *rgb = 0x336699;
    *tolerance = 8;
    return true;
}

static void commands(void)
{
    Overlay *o = overlay_find(pet);
    CHECK(o != NULL, "loaded test character");
    if (!o) return;
    overlay_command(o, OVERLAY_CMD_PAUSE);
    CHECK(o->paused, "pause");
    CHECK(yagp_set_paused(engine, pet, 1) == YAGP_OK && o->paused, "pause is idempotent");
    overlay_command(o, OVERLAY_CMD_PAUSE);
    CHECK(!o->paused, "resume");
    overlay_command(o, OVERLAY_CMD_SCALE);
    CHECK(o->scale_pct == 50 && !o->scaling && !o->failed, "commit preview");
    overlay_command(o, OVERLAY_CMD_COLOR_KEY);
    CHECK(o->key_enabled && o->key_rgb == 0x336699 && o->key_tolerance == 8, "colour key");
    overlay_command(o, OVERLAY_CMD_COLOR_KEY_OFF);
    CHECK(!o->key_enabled && !o->failed, "clear colour key");

    overlay_command(o, OVERLAY_CMD_SCRIPT_PATROL);
    CHECK(o->script_state == SCRIPT_RUNNING, "built-in preset");
    overlay_command(o, OVERLAY_CMD_HIDE);
    overlay_command(o, OVERLAY_CMD_SCRIPT_NONE);
    overlay_command(o, OVERLAY_CMD_HIDE);
    CHECK(!o->hidden && o->surface && o->script_state == SCRIPT_NONE, "show without script");
    overlay_command(o, OVERLAY_CMD_REPLACE);
    CHECK(picks == 1, "open picker");
    cli_context_menu(o, 0, 0);
    CHECK(!overlay_find(pet) && picks == 1, "discard action after removal");
}

int main(void)
{
    if (yagp_create(NULL, &engine) != YAGP_OK) return 1;
    YagpResult r = yagp_load_file(engine, L"" YAGP_SOURCE_DIR "/example/legacy-demo/main.gif", NULL, &pet);
    if (r == YAGP_OK) RUN_TEST(commands);
    if (yagp_destroy(engine) != YAGP_OK || r != YAGP_OK) return 1;
    return test_finish("cli_menu");
}
