/*
 * reichide/ui/quick_pick.h — reusable modal fuzzy picker dialog.
 *
 * Responsibility: a search entry + filtered/ranked list (quick open files,
 * command palette, ...). Filtering uses core/fuzzy scoring; rows show a title
 * (left, bold) and optional detail (right, dim). Up/Down/PageUp/PageDown move
 * the selection, Enter activates the selected/first row, Escape closes.
 *
 * Ownership: rh_quick_pick_new() returns an object owned by the caller.
 * rh_quick_pick_present() takes ownership and frees it after its window is
 * destroyed; @on_destroy is called just before the object is freed so async
 * producers can drop their pointer without use-after-free. @on_activate runs
 * before the window is destroyed while @user_data stays valid.
 */
#ifndef REICHIDE_UI_QUICK_PICK_H
#define REICHIDE_UI_QUICK_PICK_H

#include <gtk/gtk.h>

typedef struct _RhQuickPick RhQuickPick;

typedef void (*RhQuickPickActivateFunc)(const char *id, gpointer user_data);

typedef struct {
    const char *title;        /* window title, default "Quick Pick" */
    const char *placeholder;  /* search entry placeholder */
    const char *empty_text;   /* status when no item matches */
    int width;                /* 0 = 560 */
    int height;               /* 0 = 420 */
    guint max_results;        /* 0 = 200 rows shown at a time */
} RhQuickPickOptions;

RhQuickPickOptions rh_quick_pick_options_default(void);

/* Create a picker bound transiently to @parent (may be NULL). All option
 * strings are copied. */
RhQuickPick *rh_quick_pick_new(GtkWindow *parent,
                               const RhQuickPickOptions *options);

/* Append an item before or while the window is open. @id is passed back to
 * the activation callback; @search_text defaults to title + detail. Strings
 * are copied. Call rh_quick_pick_refresh() after a batch of additions. */
void rh_quick_pick_add(RhQuickPick *self, const char *id, const char *title,
                       const char *detail, const char *search_text);

/* Remove all items and rows (safe before/while open). */
void rh_quick_pick_clear(RhQuickPick *self);

/* Recompute visible rows from the current query and select the first row. */
void rh_quick_pick_refresh(RhQuickPick *self);

/* Override the bottom status line (e.g. "Indexing files…"). Passing NULL
 * restores automatic "N of M" / empty-text status. */
void rh_quick_pick_set_status(RhQuickPick *self, const char *text);
void rh_quick_pick_set_empty_text(RhQuickPick *self, const char *text);

/* Show the window modally and grab focus on the search entry. Transfers
 * ownership of @self. */
void rh_quick_pick_present(RhQuickPick *self,
                           RhQuickPickActivateFunc on_activate,
                           gpointer user_data, GDestroyNotify on_destroy,
                           gpointer destroy_data);

#endif /* REICHIDE_UI_QUICK_PICK_H */
