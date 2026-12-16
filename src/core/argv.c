/*
 * reichide/core/argv.c — shell-like tokenizer matching the Java engine's
 * org.reicharch.ide.engine.util.Argv semantics for jvm_args/args strings.
 */
#include "reichide/core/argv.h"

#include <gio/gio.h>
#include <string.h>

GPtrArray *rh_argv_split(const char *text, GError **error) {
    GPtrArray *args = g_ptr_array_new_with_free_func(g_free);
    if (text == NULL) {
        return args;
    }
    GString *current = g_string_new(NULL);
    gboolean in_single = FALSE;
    gboolean in_double = FALSE;
    gboolean has_token = FALSE;
    size_t length = strlen(text);
    for (size_t i = 0; i < length; i++) {
        char c = text[i];
        if (in_single) {
            if (c == '\'') {
                in_single = FALSE;
            } else {
                g_string_append_c(current, c);
            }
            has_token = TRUE;
        } else if (in_double) {
            if (c == '"') {
                in_double = FALSE;
            } else if (c == '\\' && i + 1 < length &&
                       (text[i + 1] == '"' || text[i + 1] == '\\')) {
                g_string_append_c(current, text[++i]);
            } else {
                g_string_append_c(current, c);
            }
            has_token = TRUE;
        } else if (c == '\'') {
            in_single = TRUE;
            has_token = TRUE;
        } else if (c == '"') {
            in_double = TRUE;
            has_token = TRUE;
        } else if (c == '\\' && i + 1 < length) {
            g_string_append_c(current, text[++i]);
            has_token = TRUE;
        } else if (g_ascii_isspace(c)) {
            if (has_token) {
                g_ptr_array_add(args, g_strdup(current->str));
                g_string_truncate(current, 0);
                has_token = FALSE;
            }
        } else {
            g_string_append_c(current, c);
            has_token = TRUE;
        }
    }
    if (in_single || in_double) {
        g_string_free(current, TRUE);
        g_ptr_array_unref(args);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Unterminated quote in arguments");
        return NULL;
    }
    if (has_token) {
        g_ptr_array_add(args, g_strdup(current->str));
    }
    g_string_free(current, TRUE);
    return args;
}
