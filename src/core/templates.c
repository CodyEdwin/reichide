/*
 * reichide/core/templates.c — Surround With code template expansion.
 */
#include "reichide/core/templates.h"

#include <string.h>

typedef struct {
    const char *id;
    const char *label;
    const char *detail;
} SurroundTemplate;

static const SurroundTemplate TEMPLATES[] = {
    {"if", "if", "if (condition) { ... }"},
    {"if_else", "if / else", "if (condition) { ... } else { ... }"},
    {"for", "for", "for (init; condition; update) { ... }"},
    {"for_each", "for-each", "for (Type item : collection) { ... }"},
    {"while", "while", "while (condition) { ... }"},
    {"do_while", "do-while", "do { ... } while (condition);"},
    {"try_catch", "try / catch", "try { ... } catch (Exception e) { ... }"},
    {"try_resources", "try-with-resources", "try (resource) { ... }"},
    {"synchronized", "synchronized", "synchronized (lock) { ... }"},
    {"block", "block", "{ ... }"},
};

typedef struct {
    GString *out;
    int chars;
    GArray *stops; /* RhSnippetStop, in tabstop order */
} Builder;

static void builder_append(Builder *b, const char *text) {
    if (text == NULL || text[0] == '\0') {
        return;
    }
    b->chars += (int)g_utf8_strlen(text, -1);
    g_string_append(b->out, text);
}

static void builder_append_indent(Builder *b, const char *base,
                                  const char *unit) {
    builder_append(b, base);
    builder_append(b, unit);
}

static void builder_placeholder(Builder *b, const char *text) {
    int start = b->chars;
    builder_append(b, text);
    RhSnippetStop stop = {.start = start, .end = b->chars};
    g_array_append_val(b->stops, stop);
}

static void builder_newline(Builder *b) {
    g_string_append_c(b->out, '\n');
    b->chars++;
}

/* Append one line of @selected_text without its original base indent, with
 * one extra indent level. Blank lines stay empty (no trailing whitespace). */
static void builder_body_line(Builder *b, const char *base,
                              const char *unit, const char *line,
                              gsize len) {
    while (len > 0 && line[len - 1] == '\r') {
        len--;
    }
    const char *content = line;
    gsize content_len = len;
    gsize base_len = strlen(base);
    if (base_len > 0 && content_len >= base_len &&
        strncmp(content, base, base_len) == 0) {
        content += base_len;
        content_len -= base_len;
    }
    int only_space = 1;
    for (gsize i = 0; i < content_len; i++) {
        if (content[i] != ' ' && content[i] != '\t') {
            only_space = 0;
            break;
        }
    }
    if (only_space) {
        return;
    }
    builder_append_indent(b, base, unit);
    char *part = g_strndup(content, content_len);
    builder_append(b, part);
    g_free(part);
}

static void builder_body(Builder *b, const char *selected_text,
                         const char *base, const char *unit,
                         gboolean use_placeholder) {
    if (selected_text == NULL || selected_text[0] == '\0') {
        if (use_placeholder) {
            builder_append_indent(b, base, unit);
            builder_placeholder(b, "");
        }
        return;
    }
    const char *p = selected_text;
    gboolean first = TRUE;
    while (TRUE) {
        const char *nl = strchr(p, '\n');
        const char *end = nl != NULL ? nl : p + strlen(p);
        if (!first) {
            /* previous line newline already emitted */
        }
        builder_body_line(b, base, unit, p, (gsize)(end - p));
        if (nl == NULL) {
            break;
        }
        builder_newline(b);
        first = FALSE;
        p = nl + 1;
        /* Ignore a trailing newline at the very end of the selection. */
        if (*p == '\0') {
            break;
        }
    }
}

static gboolean is_known_template(const char *id) {
    if (id == NULL) {
        return FALSE;
    }
    for (guint i = 0; i < G_N_ELEMENTS(TEMPLATES); i++) {
        if (g_strcmp0(TEMPLATES[i].id, id) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

guint rh_surround_template_count(void) {
    return G_N_ELEMENTS(TEMPLATES);
}

const char *rh_surround_template_id(guint index) {
    return index < G_N_ELEMENTS(TEMPLATES) ? TEMPLATES[index].id : NULL;
}

const char *rh_surround_template_label(guint index) {
    return index < G_N_ELEMENTS(TEMPLATES) ? TEMPLATES[index].label : NULL;
}

const char *rh_surround_template_detail(guint index) {
    return index < G_N_ELEMENTS(TEMPLATES) ? TEMPLATES[index].detail : NULL;
}

gboolean rh_surround_build(const char *template_id,
                           const char *selected_text,
                           const char *base_indent,
                           const char *indent_unit,
                           RhSnippetResult *out) {
    if (out == NULL || !is_known_template(template_id)) {
        return FALSE;
    }
    const char *base = base_indent != NULL ? base_indent : "";
    const char *unit = indent_unit != NULL ? indent_unit : "    ";
    const char *text = selected_text != NULL ? selected_text : "";
    gboolean has_body = text[0] != '\0';

    Builder *b = g_new0(Builder, 1);
    b->out = g_string_new(NULL);
    b->stops = g_array_new(FALSE, FALSE, sizeof(RhSnippetStop));

    if (g_strcmp0(template_id, "if") == 0 ||
        g_strcmp0(template_id, "if_else") == 0) {
        builder_append(b, base);
        builder_append(b, "if (");
        builder_placeholder(b, "condition");
        builder_append(b, ") {");
        builder_newline(b);
        builder_body(b, text, base, unit, !has_body);
        builder_newline(b);
        builder_append(b, base);
        builder_append(b, "}");
        if (g_strcmp0(template_id, "if_else") == 0) {
            builder_append(b, " else {");
            builder_newline(b);
            if (!has_body) {
                builder_append_indent(b, base, unit);
                builder_placeholder(b, "");
                builder_newline(b);
            } else {
                /* Keep an editable else placeholder after the selected body. */
                builder_append_indent(b, base, unit);
                builder_placeholder(b, "");
                builder_newline(b);
            }
            builder_append(b, base);
            builder_append(b, "}");
        }
    } else if (g_strcmp0(template_id, "for") == 0) {
        builder_append(b, base);
        builder_append(b, "for (");
        builder_placeholder(b, "int i = 0");
        builder_append(b, "; ");
        builder_placeholder(b, "i < limit");
        builder_append(b, "; ");
        builder_placeholder(b, "i++");
        builder_append(b, ") {");
        builder_newline(b);
        builder_body(b, text, base, unit, !has_body);
        builder_newline(b);
        builder_append(b, base);
        builder_append(b, "}");
    } else if (g_strcmp0(template_id, "for_each") == 0) {
        builder_append(b, base);
        builder_append(b, "for (");
        builder_placeholder(b, "Type item");
        builder_append(b, " : ");
        builder_placeholder(b, "collection");
        builder_append(b, ") {");
        builder_newline(b);
        builder_body(b, text, base, unit, !has_body);
        builder_newline(b);
        builder_append(b, base);
        builder_append(b, "}");
    } else if (g_strcmp0(template_id, "while") == 0) {
        builder_append(b, base);
        builder_append(b, "while (");
        builder_placeholder(b, "condition");
        builder_append(b, ") {");
        builder_newline(b);
        builder_body(b, text, base, unit, !has_body);
        builder_newline(b);
        builder_append(b, base);
        builder_append(b, "}");
    } else if (g_strcmp0(template_id, "do_while") == 0) {
        builder_append(b, base);
        builder_append(b, "do {");
        builder_newline(b);
        builder_body(b, text, base, unit, !has_body);
        builder_newline(b);
        builder_append(b, base);
        builder_append(b, "} while (");
        builder_placeholder(b, "condition");
        builder_append(b, ");");
    } else if (g_strcmp0(template_id, "try_catch") == 0) {
        builder_append(b, base);
        builder_append(b, "try {");
        builder_newline(b);
        builder_body(b, text, base, unit, !has_body);
        builder_newline(b);
        builder_append(b, base);
        builder_append(b, "} catch (");
        builder_placeholder(b, "Exception e");
        builder_append(b, ") {");
        builder_newline(b);
        builder_append_indent(b, base, unit);
        builder_append(b, "e.printStackTrace();");
        builder_newline(b);
        builder_append(b, base);
        builder_append(b, "}");
    } else if (g_strcmp0(template_id, "try_resources") == 0) {
        builder_append(b, base);
        builder_append(b, "try (");
        builder_placeholder(b, "AutoCloseable resource");
        builder_append(b, ") {");
        builder_newline(b);
        builder_body(b, text, base, unit, !has_body);
        builder_newline(b);
        builder_append(b, base);
        builder_append(b, "}");
    } else if (g_strcmp0(template_id, "synchronized") == 0) {
        builder_append(b, base);
        builder_append(b, "synchronized (");
        builder_placeholder(b, "lock");
        builder_append(b, ") {");
        builder_newline(b);
        builder_body(b, text, base, unit, !has_body);
        builder_newline(b);
        builder_append(b, base);
        builder_append(b, "}");
    } else if (g_strcmp0(template_id, "block") == 0) {
        builder_append(b, base);
        builder_append(b, "{");
        builder_newline(b);
        builder_body(b, text, base, unit, !has_body);
        builder_newline(b);
        builder_append(b, base);
        builder_append(b, "}");
    }

    int chars = b->chars;
    out->text = g_string_free(b->out, FALSE);
    out->stops = b->stops;
    if (out->stops->len > 0) {
        RhSnippetStop *first = &g_array_index(out->stops, RhSnippetStop, 0);
        out->sel_start = first->start;
        out->sel_end = first->end;
    } else {
        out->sel_start = chars;
        out->sel_end = chars;
    }
    out->exit_pos = chars;
    g_free(b);
    return TRUE;
}
