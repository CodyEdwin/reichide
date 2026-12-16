/*
 * reichide/ui/quick_open.c — async workspace file quick-open implementation.
 */
#include "reichide/ui/quick_open.h"

#include "reichide/core/workspace.h"
#include "reichide/ui/quick_pick.h"

#include <string.h>

#define QUICK_OPEN_MAX_FILES 20000

typedef struct {
    GPtrArray *files; /* char* relative paths */
    gboolean truncated;
    char *error;
} QuickScanOutcome;

typedef struct {
    int ref_count;
    char *root;
    RhQuickOpenFunc on_open;
    gpointer user_data;
    RhQuickPick *picker; /* NULL once the dialog has been destroyed */
} QuickOpenState;

static QuickOpenState *quick_open_state_ref(QuickOpenState *state) {
    state->ref_count++;
    return state;
}

static void quick_open_state_unref(QuickOpenState *state) {
    if (state == NULL) {
        return;
    }
    state->ref_count--;
    if (state->ref_count == 0) {
        g_free(state->root);
        g_free(state);
    }
}

static void scan_outcome_free(gpointer data) {
    QuickScanOutcome *outcome = data;
    if (outcome == NULL) {
        return;
    }
    if (outcome->files != NULL) {
        g_ptr_array_unref(outcome->files);
    }
    g_free(outcome->error);
    g_free(outcome);
}

static gboolean has_binary_extension(const char *name) {
    if (name == NULL) {
        return FALSE;
    }
    const char *dot = strrchr(name, '.');
    if (dot == NULL || dot == name || dot[1] == '\0') {
        return FALSE;
    }
    char *ext = g_ascii_strdown(dot + 1, -1);
    static const char *const binary_extensions[] = {
        "png", "jpg", "jpeg", "gif", "bmp", "ico", "webp", "tiff", "tif",
        "psd", "pdf", "zip", "tar", "gz", "tgz", "bz2", "xz", "7z", "rar",
        "jar", "war", "ear", "class", "o", "a", "so", "dll", "dylib", "exe",
        "bin", "dat", "db", "sqlite", "sqlite3", "mp3", "mp4", "m4a", "mkv",
        "mov", "avi", "wav", "ogg", "flac", "webm", "opus", "ttf", "otf",
        "woff", "woff2", "eot", "iso", "dmg", "img", "pyc", "pyo", "wasm",
    };
    gboolean binary = FALSE;
    for (size_t i = 0; i < G_N_ELEMENTS(binary_extensions); i++) {
        if (g_strcmp0(ext, binary_extensions[i]) == 0) {
            binary = TRUE;
            break;
        }
    }
    g_free(ext);
    return binary;
}

static void collect_files(const RhNode *node, const char *root_path,
                          GPtrArray *files, gboolean *truncated) {
    if (node == NULL || *truncated) {
        return;
    }
    if (rh_node_kind(node) == RH_NODE_DIR) {
        GPtrArray *children = rh_node_children(node);
        if (children == NULL) {
            return;
        }
        for (guint i = 0; i < children->len && !*truncated; i++) {
            collect_files(g_ptr_array_index(children, i), root_path, files,
                          truncated);
        }
        return;
    }
    if (rh_node_kind(node) != RH_NODE_FILE) {
        return;
    }
    if (has_binary_extension(rh_node_name(node))) {
        return;
    }
    if (files->len >= QUICK_OPEN_MAX_FILES) {
        *truncated = TRUE;
        return;
    }
    const char *full = rh_node_path(node);
    size_t root_len = strlen(root_path);
    const char *relative = full;
    if (root_len > 0 && strncmp(full, root_path, root_len) == 0) {
        const char *tail = full + root_len;
        if (root_len > 0 && root_path[root_len - 1] == '/') {
            relative = tail;
        } else if (*tail == '/') {
            relative = tail + 1;
        }
    }
    if (relative != NULL && relative[0] != '\0') {
        g_ptr_array_add(files, g_strdup(relative));
    }
}

static void scan_worker(GTask *task, gpointer source_object,
                        gpointer task_data, GCancellable *cancellable) {
    (void)source_object;
    (void)cancellable;
    const char *root = task_data;
    QuickScanOutcome *outcome = g_new0(QuickScanOutcome, 1);
    RhScanOptions opts = rh_scan_options_default();
    GError *error = NULL;
    RhNode *tree = rh_workspace_scan(root, &opts, &error);
    if (tree == NULL) {
        outcome->error = g_strdup(error != NULL ? error->message
                                                : "Cannot scan workspace");
        g_clear_error(&error);
        g_task_return_pointer(task, outcome, scan_outcome_free);
        return;
    }
    outcome->files = g_ptr_array_new_with_free_func(g_free);
    collect_files(tree, rh_node_path(tree), outcome->files,
                  &outcome->truncated);
    rh_workspace_free(tree);
    g_task_return_pointer(task, outcome, scan_outcome_free);
}

static void on_scan_complete(GObject *source, GAsyncResult *result,
                             gpointer user_data) {
    (void)source;
    QuickOpenState *state = user_data;
    QuickScanOutcome *outcome = g_task_propagate_pointer(G_TASK(result), NULL);
    if (outcome == NULL) {
        if (state->picker != NULL) {
            rh_quick_pick_set_status(state->picker, "Workspace scan failed");
        }
        quick_open_state_unref(state);
        return;
    }
    if (state->picker != NULL) {
        if (outcome->error != NULL) {
            rh_quick_pick_set_status(state->picker, outcome->error);
        } else {
            for (guint i = 0; i < outcome->files->len; i++) {
                const char *relative = g_ptr_array_index(outcome->files, i);
                char *full = g_build_filename(state->root, relative, NULL);
                char *title = g_path_get_basename(relative);
                char *dir = g_path_get_dirname(relative);
                const char *detail = g_strcmp0(dir, ".") == 0 ? "" : dir;
                rh_quick_pick_add(state->picker, full, title, detail,
                                  relative);
                g_free(dir);
                g_free(title);
                g_free(full);
            }
            if (outcome->truncated) {
                rh_quick_pick_set_status(state->picker, NULL);
                char *note = g_strdup_printf("%u files (limit reached)",
                                             outcome->files->len);
                rh_quick_pick_set_status(state->picker, note);
                g_free(note);
            } else {
                rh_quick_pick_set_status(state->picker, NULL);
            }
        }
    }
    scan_outcome_free(outcome);
    quick_open_state_unref(state);
}

static void on_picker_activate(const char *id, gpointer user_data) {
    QuickOpenState *state = user_data;
    if (state->on_open != NULL && id != NULL) {
        state->on_open(id, state->user_data);
    }
}

static void on_picker_destroy(gpointer data) {
    QuickOpenState *state = data;
    state->picker = NULL;
    quick_open_state_unref(state);
}

void rh_quick_open_present(GtkWindow *parent, const char *workspace_root,
                           RhQuickOpenFunc on_open, gpointer user_data) {
    QuickOpenState *state = g_new0(QuickOpenState, 1);
    state->ref_count = 1;
    state->root = workspace_root != NULL && workspace_root[0] != '\0'
                      ? g_canonicalize_filename(workspace_root, NULL)
                      : NULL;
    state->on_open = on_open;
    state->user_data = user_data;

    RhQuickPickOptions opts = rh_quick_pick_options_default();
    opts.title = "Quick Open";
    opts.placeholder = "Search files by name or path";
    opts.empty_text = "No matching files";
    opts.width = 620;
    opts.height = 440;
    RhQuickPick *picker = rh_quick_pick_new(parent, &opts);
    state->picker = picker;
    if (state->root == NULL) {
        rh_quick_pick_set_status(picker, "Open a folder to quick-open files");
        rh_quick_pick_set_empty_text(picker, "No workspace folder");
        rh_quick_pick_present(picker, on_picker_activate, state,
                              on_picker_destroy, state);
        return;
    }
    rh_quick_pick_set_status(picker, "Indexing files\xE2\x80\xA6");
    rh_quick_pick_present(picker, on_picker_activate, state, on_picker_destroy,
                          state);

    GTask *task = g_task_new(NULL, NULL, on_scan_complete,
                             quick_open_state_ref(state));
    g_task_set_task_data(task, g_strdup(state->root), g_free);
    g_task_run_in_thread(task, scan_worker);
    g_object_unref(task);
}
