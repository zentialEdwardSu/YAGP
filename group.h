#ifndef YAGP_GROUP_H
#define YAGP_GROUP_H

/* Overlay group management: groups bind related overlays (typically imported
 * from a *.compose file) so they can be hidden, shown, or removed together. */

#include "config.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

typedef struct Group {
    struct Group *next;
    uint64_t uid;
    wchar_t *name;
    wchar_t *folder;
    bool hidden;
    bool removing; /* group_remove is deleting members; don't auto-delete early. */
} Group;

/* Creates a new group, assigns a unique uid, and appends it to g_app.groups. */
Group *group_create(const wchar_t *name, const wchar_t *folder);
/* Unlinks and frees g without touching member overlays (caller detaches them). */
void group_destroy(Group *g);
/* Looks up a group by its persistent uid, or NULL if not found. */
Group *group_find_uid(uint64_t uid);
/* Case-insensitive lookup by normalized group folder path. */
Group *group_find_folder(const wchar_t *folder);
/* Returns the number of live overlays currently belonging to g. */
int group_member_count(const Group *g);
/* Returns true if g has no remaining live overlays. */
bool group_is_empty(const Group *g);
/* Hides or shows every overlay in g and persists the change. */
void group_set_hidden(Group *g, bool hidden);
/* Removes every member overlay in g and then destroys g itself. */
void group_remove(Group *g);
/* Called by app_remove_overlay after a member leaves: destroys an empty group. */
void group_after_member_removed(Group *g);

#define GROUP_MEMBER_LIMIT 128
typedef struct GroupEntry {
    OverlayConfig cfg;
    bool has_position;
    int leader_index; /* -1 = independent */
} GroupEntry;

/* The same atomic creation and binding path serves both hosts. */
bool group_load(const wchar_t *name, const wchar_t *folder, const GroupEntry *entries, int count, wchar_t *err,
                size_t cap);

#endif
