/*
 * reichide/core/junit_results.c — JUnit XML failure parser.
 */
#include "reichide/core/junit_results.h"

#include <string.h>

typedef struct {
    GPtrArray *failures;
    char *class_name;
    char *test_name;
    gboolean in_failure;
    char *failure_type;
    char *failure_message;
    GString *failure_text;
    gboolean in_testcase;
} ParseState;

static void clear_failure_state(ParseState *st) {
    g_free(st->failure_type);
    g_free(st->failure_message);
    if (st->failure_text != NULL) {
        g_string_free(st->failure_text, TRUE);
    }
    st->failure_type = NULL;
    st->failure_message = NULL;
    st->failure_text = NULL;
    st->in_failure = FALSE;
}

void rh_junit_failure_free(gpointer data) {
    RhJunitFailure *f = data;
    if (f == NULL) {
        return;
    }
    g_free(f->class_name);
    g_free(f->test_name);
    g_free(f->type);
    g_free(f->message);
    g_free(f->detail);
    g_free(f->expected);
    g_free(f->actual);
    g_free(f);
}

static char *trim_copy(const char *start, const char *end) {
    while (start < end && (*start == ' ' || *start == '\t' ||
                           *start == '\n' || *start == '\r')) {
        start++;
    }
    while (end > start && (end[-1] == ' ' || end[-1] == '\t' ||
                           end[-1] == '\n' || end[-1] == '\r')) {
        end--;
    }
    return g_strndup(start, (gsize)(end - start));
}

static void strip_angle_brackets(char **text) {
    if (text == NULL || *text == NULL) {
        return;
    }
    gsize len = strlen(*text);
    if (len >= 2 && (*text)[0] == '<' && (*text)[len - 1] == '>') {
        char *inner = g_strndup(*text + 1, len - 2);
        g_free(*text);
        *text = inner;
    }
}

static void extract_expected_actual(const char *source, char **expected,
                                    char **actual) {
    if (source == NULL || *expected != NULL) {
        return;
    }
    const char *exp = strstr(source, "expected:");
    const char *was = exp != NULL ? strstr(exp, "but was:") : NULL;
    if (exp == NULL || was == NULL) {
        return;
    }
    const char *exp_start = exp + strlen("expected:");
    *expected = trim_copy(exp_start, was);
    const char *act_start = was + strlen("but was:");
    const char *act_end = act_start;
    while (*act_end != '\0' && *act_end != '\n' && *act_end != '\r') {
        act_end++;
    }
    *actual = trim_copy(act_start, act_end);
    strip_angle_brackets(expected);
    strip_angle_brackets(actual);
}

static void on_start_element(GMarkupParseContext *context,
                             const gchar *element_name,
                             const gchar **attribute_names,
                             const gchar **attribute_values,
                             gpointer user_data, GError **error) {
    (void)context;
    (void)error;
    ParseState *st = user_data;
    if (strcmp(element_name, "testcase") == 0) {
        g_free(st->class_name);
        g_free(st->test_name);
        st->class_name = g_strdup("");
        st->test_name = g_strdup("");
        st->in_testcase = TRUE;
        for (int i = 0; attribute_names[i] != NULL; i++) {
            if (strcmp(attribute_names[i], "classname") == 0) {
                g_free(st->class_name);
                st->class_name = g_strdup(attribute_values[i]);
            } else if (strcmp(attribute_names[i], "name") == 0) {
                g_free(st->test_name);
                st->test_name = g_strdup(attribute_values[i]);
            }
        }
    } else if (st->in_testcase &&
               (strcmp(element_name, "failure") == 0 ||
                strcmp(element_name, "error") == 0)) {
        clear_failure_state(st);
        st->in_failure = TRUE;
        st->failure_type = g_strdup("");
        st->failure_message = g_strdup("");
        st->failure_text = g_string_new(NULL);
        for (int i = 0; attribute_names[i] != NULL; i++) {
            if (strcmp(attribute_names[i], "type") == 0) {
                g_free(st->failure_type);
                st->failure_type = g_strdup(attribute_values[i]);
            } else if (strcmp(attribute_names[i], "message") == 0) {
                g_free(st->failure_message);
                st->failure_message = g_strdup(attribute_values[i]);
            }
        }
    }
}

static void on_text(GMarkupParseContext *context, const gchar *text,
                    gsize text_len, gpointer user_data, GError **error) {
    (void)context;
    (void)error;
    ParseState *st = user_data;
    if (st->in_failure && st->failure_text != NULL) {
        g_string_append_len(st->failure_text, text, (gssize)text_len);
    }
}

static void on_end_element(GMarkupParseContext *context,
                           const gchar *element_name, gpointer user_data,
                           GError **error) {
    (void)context;
    (void)error;
    ParseState *st = user_data;
    if (st->in_failure &&
        (strcmp(element_name, "failure") == 0 ||
         strcmp(element_name, "error") == 0)) {
        RhJunitFailure *f = g_new0(RhJunitFailure, 1);
        f->class_name = g_strdup(st->class_name != NULL ? st->class_name : "");
        f->test_name = g_strdup(st->test_name != NULL ? st->test_name : "");
        f->type = g_strdup(st->failure_type != NULL ? st->failure_type : "");
        f->message = g_strdup(st->failure_message != NULL
                                  ? st->failure_message : "");
        f->detail = g_strdup(st->failure_text != NULL
                                 ? st->failure_text->str : "");
        f->expected = NULL;
        f->actual = NULL;
        extract_expected_actual(f->message, &f->expected, &f->actual);
        if (f->expected == NULL) {
            extract_expected_actual(f->detail, &f->expected, &f->actual);
        }
        if (f->expected == NULL) {
            f->expected = g_strdup("");
        }
        if (f->actual == NULL) {
            f->actual = g_strdup("");
        }
        g_ptr_array_add(st->failures, f);
        clear_failure_state(st);
    } else if (strcmp(element_name, "testcase") == 0) {
        st->in_testcase = FALSE;
        clear_failure_state(st);
    }
}

GPtrArray *rh_junit_failures_parse(const char *xml, guint len,
                                   GError **error) {
    GPtrArray *failures = g_ptr_array_new_with_free_func(rh_junit_failure_free);
    if (xml == NULL || len == 0) {
        return failures;
    }
    ParseState st = {.failures = failures};
    GMarkupParser parser = {
        .start_element = on_start_element,
        .end_element = on_end_element,
        .text = on_text,
    };
    GMarkupParseContext *ctx = g_markup_parse_context_new(&parser, 0, &st,
                                                          NULL);
    gboolean ok = g_markup_parse_context_parse(ctx, xml, (gssize)len, error) &&
                  g_markup_parse_context_end_parse(ctx, error);
    g_markup_parse_context_free(ctx);
    clear_failure_state(&st);
    g_free(st.class_name);
    g_free(st.test_name);
    if (!ok) {
        g_ptr_array_unref(failures);
        return NULL;
    }
    return failures;
}

GPtrArray *rh_junit_failures_parse_path(const char *path, GError **error) {
    char *content = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &content, &len, error)) {
        return NULL;
    }
    GPtrArray *result = rh_junit_failures_parse(content, (guint)len, error);
    g_free(content);
    return result;
}
