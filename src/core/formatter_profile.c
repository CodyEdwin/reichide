/*
 * reichide/core/formatter_profile.c — Eclipse formatter profile conversion.
 */
#include "reichide/core/formatter_profile.h"

#include "reichide/core/util.h"

#include <gio/gio.h>
#include <string.h>

#define FORMATTER_PREFIX "org.eclipse.jdt.core.formatter."

typedef struct {
    gboolean saw_profiles;
    gboolean saw_profile;
    guint settings;
    char *first_name;
    char *preferred_name;
} XmlInfo;

static gint compare_string_keys(gconstpointer a, gconstpointer b,
                                gpointer user_data) {
    (void)user_data;
    return g_strcmp0((const char *)a, (const char *)b);
}

static char *xml_escape(const char *value) {
    GString *out = g_string_new(NULL);
    for (const char *p = value != NULL ? value : ""; *p != '\0'; p++) {
        switch (*p) {
        case '&': g_string_append(out, "&amp;"); break;
        case '<': g_string_append(out, "&lt;"); break;
        case '>': g_string_append(out, "&gt;"); break;
        case '"': g_string_append(out, "&quot;"); break;
        case '\'': g_string_append(out, "&apos;"); break;
        default: g_string_append_c(out, *p); break;
        }
    }
    return g_string_free(out, FALSE);
}

static char *properties_unescape(const char *value) {
    GString *out = g_string_new(NULL);
    for (const char *p = value != NULL ? value : ""; *p != '\0'; p++) {
        if (*p != '\\' || p[1] == '\0') {
            g_string_append_c(out, *p);
            continue;
        }
        p++;
        switch (*p) {
        case 't': g_string_append_c(out, '\t'); break;
        case 'n': g_string_append_c(out, '\n'); break;
        case 'r': g_string_append_c(out, '\r'); break;
        case 'f': g_string_append_c(out, '\f'); break;
        case 'u': {
            gunichar ch = 0;
            gboolean ok = TRUE;
            for (int i = 1; i <= 4; i++) {
                char c = p[i];
                if (c == '\0') {
                    ok = FALSE;
                    break;
                }
                ch <<= 4;
                if (c >= '0' && c <= '9') {
                    ch |= (gunichar)(c - '0');
                } else if (c >= 'a' && c <= 'f') {
                    ch |= (gunichar)(c - 'a' + 10);
                } else if (c >= 'A' && c <= 'F') {
                    ch |= (gunichar)(c - 'A' + 10);
                } else {
                    ok = FALSE;
                    break;
                }
            }
            if (ok) {
                g_string_append_unichar(out, ch);
                p += 4;
            } else {
                g_string_append_c(out, 'u');
            }
            break;
        }
        default: g_string_append_c(out, *p); break;
        }
    }
    return g_string_free(out, FALSE);
}

/* Find the first unescaped '=' separator in a properties line. */
static const char *find_separator(const char *line) {
    for (const char *p = line; *p != '\0'; p++) {
        if (*p != '=') {
            continue;
        }
        gboolean escaped = FALSE;
        for (const char *q = p - 1; q >= line && *q == '\\'; q--) {
            escaped = !escaped;
        }
        if (!escaped) {
            return p;
        }
    }
    return NULL;
}

static const char *normalize_key(const char *raw) {
    const char *key = raw;
    /* Eclipse .epf exports can prefix keys with /instance/<plugin>/. */
    if (g_str_has_prefix(key, "/instance/")) {
        const char *slash = strchr(key + strlen("/instance/"), '/');
        if (slash != NULL) {
            key = slash + 1;
        }
    }
    /* Some exports include a /default/ or /configuration/ scope prefix. */
    if (key[0] == '/') {
        const char *slash = strchr(key + 1, '/');
        if (slash != NULL) {
            key = slash + 1;
        }
    }
    return key;
}

gboolean rh_formatter_epf_to_xml(const char *epf_text, const char *profile_name,
                                 char **out_xml, guint *out_count,
                                 GError **error) {
    if (out_xml != NULL) {
        *out_xml = NULL;
    }
    if (out_count != NULL) {
        *out_count = 0;
    }
    if (epf_text == NULL || epf_text[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Formatter profile text is empty");
        return FALSE;
    }
    GTree *settings = g_tree_new_full(compare_string_keys, NULL, g_free,
                                      g_free);
    char **lines = g_strsplit_set(epf_text, "\r\n", -1);
    for (guint i = 0; lines[i] != NULL; i++) {
        char *line = g_strstrip(lines[i]);
        if (line[0] == '\0' || line[0] == '#' || line[0] == '!') {
            continue;
        }
        const char *eq = find_separator(line);
        if (eq == NULL) {
            continue;
        }
        char *raw_key = g_strstrip(g_strndup(line, (gsize)(eq - line)));
        const char *plain = normalize_key(raw_key);
        if (!g_str_has_prefix(plain, FORMATTER_PREFIX)) {
            g_free(raw_key);
            continue;
        }
        const char *id = plain;
        if (id[strlen(FORMATTER_PREFIX)] == '\0') {
            g_free(raw_key);
            continue;
        }
        char *raw_value = g_strdup(eq + 1);
        char *trimmed = g_strstrip(raw_value);
        char *value = properties_unescape(trimmed);
        g_free(raw_value);
        g_tree_replace(settings, g_strdup(id), value);
        g_free(raw_key);
    }
    g_strfreev(lines);
    guint count = (guint)g_tree_nnodes(settings);
    if (count == 0) {
        g_tree_unref(settings);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "No Eclipse formatter settings found "
                    "(expected org.eclipse.jdt.core.formatter.* keys)");
        return FALSE;
    }
    const char *name = profile_name != NULL && profile_name[0] != '\0'
        ? profile_name : "ReichIDE Imported";
    char *escaped_name = xml_escape(name);
    GString *out = g_string_new(NULL);
    g_string_append(out,
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"no\"?>\n"
        "<profiles version=\"13\">\n");
    g_string_append_printf(out,
        "<profile kind=\"CodeFormatterProfile\" name=\"%s\" version=\"13\">\n",
        escaped_name);
    g_free(escaped_name);

    GTreeNode *node = g_tree_node_first(settings);
    while (node != NULL) {
        const char *id = g_tree_node_key(node);
        const char *value = g_tree_node_value(node);
        char *escaped_id = xml_escape(id);
        char *escaped_value = xml_escape(value);
        g_string_append_printf(out,
            "<setting id=\"%s\" value=\"%s\"/>\n",
            escaped_id, escaped_value);
        g_free(escaped_id);
        g_free(escaped_value);
        node = g_tree_node_next(node);
    }
    g_string_append(out, "</profile>\n</profiles>\n");
    g_tree_unref(settings);
    if (out_count != NULL) {
        *out_count = count;
    }
    if (out_xml != NULL) {
        *out_xml = g_string_free(out, FALSE);
    } else {
        g_string_free(out, TRUE);
    }
    return TRUE;
}

static void xml_start_element(GMarkupParseContext *context,
                              const char *element_name,
                              const char **attribute_names,
                              const char **attribute_values,
                              gpointer user_data, GError **error) {
    (void)context;
    (void)error;
    XmlInfo *info = user_data;
    if (g_strcmp0(element_name, "profiles") == 0) {
        info->saw_profiles = TRUE;
    } else if (g_strcmp0(element_name, "profile") == 0) {
        info->saw_profile = TRUE;
        const char *name = NULL;
        const char *kind = NULL;
        for (int i = 0; attribute_names[i] != NULL; i++) {
            if (g_strcmp0(attribute_names[i], "name") == 0) {
                name = attribute_values[i];
            } else if (g_strcmp0(attribute_names[i], "kind") == 0) {
                kind = attribute_values[i];
            }
        }
        if (name != NULL && name[0] != '\0') {
            if (info->first_name == NULL) {
                info->first_name = g_strdup(name);
            }
            if (info->preferred_name == NULL &&
                g_strcmp0(kind, "CodeFormatterProfile") == 0) {
                info->preferred_name = g_strdup(name);
            }
        }
    } else if (g_strcmp0(element_name, "setting") == 0) {
        info->settings++;
    }
}

static void xml_end_element(GMarkupParseContext *context,
                            const char *element_name, gpointer user_data,
                            GError **error) {
    (void)context;
    (void)element_name;
    (void)user_data;
    (void)error;
}

static gboolean parse_formatter_xml(const char *xml_text, XmlInfo *info) {
    memset(info, 0, sizeof(*info));
    GMarkupParser parser = {
        .start_element = xml_start_element,
        .end_element = xml_end_element,
    };
    GMarkupParseContext *context = g_markup_parse_context_new(
        &parser, G_MARKUP_TREAT_CDATA_AS_TEXT, info, NULL);
    GError *error = NULL;
    gboolean ok = g_markup_parse_context_parse(context, xml_text,
                                               (gssize)strlen(xml_text),
                                               &error) &&
                  g_markup_parse_context_end_parse(context, &error);
    g_clear_error(&error);
    g_markup_parse_context_free(context);
    return ok;
}

static void xml_info_clear(XmlInfo *info) {
    g_free(info->first_name);
    g_free(info->preferred_name);
    memset(info, 0, sizeof(*info));
}

gboolean rh_formatter_xml_valid(const char *xml_text, GError **error) {
    if (xml_text == NULL || xml_text[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Formatter XML is empty");
        return FALSE;
    }
    XmlInfo info;
    gboolean parsed = parse_formatter_xml(xml_text, &info);
    gboolean valid = parsed && info.saw_profiles && info.saw_profile &&
                     info.settings > 0;
    xml_info_clear(&info);
    if (!valid) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "Not an Eclipse formatter profile XML document");
        return FALSE;
    }
    return TRUE;
}

char *rh_formatter_profile_name_from_xml(const char *xml_text) {
    if (xml_text == NULL || xml_text[0] == '\0') {
        return NULL;
    }
    XmlInfo info;
    if (!parse_formatter_xml(xml_text, &info)) {
        xml_info_clear(&info);
        return NULL;
    }
    char *result = g_strdup(info.preferred_name != NULL
                                ? info.preferred_name : info.first_name);
    xml_info_clear(&info);
    return result;
}

gboolean rh_formatter_import_file(const char *source_path,
                                  const char *target_xml_path,
                                  char **out_profile_name, GError **error) {
    if (out_profile_name != NULL) {
        *out_profile_name = NULL;
    }
    if (source_path == NULL || source_path[0] == '\0' ||
        target_xml_path == NULL || target_xml_path[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Source and target paths are required");
        return FALSE;
    }
    char *content = NULL;
    gsize len = 0;
    if (!rh_read_file(source_path, &content, &len, error)) {
        return FALSE;
    }
    const char *trimmed = content;
    while (*trimmed == ' ' || *trimmed == '\t' || *trimmed == '\r' ||
           *trimmed == '\n') {
        trimmed++;
    }
    gboolean looks_xml = trimmed[0] == '<';
    char *xml = NULL;
    char *profile_name = NULL;
    gboolean ok = FALSE;
    if (looks_xml) {
        if (!rh_formatter_xml_valid(content, error)) {
            g_free(content);
            return FALSE;
        }
        xml = g_strdup(content);
        profile_name = rh_formatter_profile_name_from_xml(content);
        if (profile_name == NULL) {
            profile_name = g_strdup("ReichIDE Imported");
        }
        ok = TRUE;
    } else {
        ok = rh_formatter_epf_to_xml(content, "ReichIDE Imported", &xml,
                                     NULL, error);
        if (ok) {
            profile_name = g_strdup("ReichIDE Imported");
        }
    }
    g_free(content);
    if (!ok) {
        g_free(xml);
        g_free(profile_name);
        return FALSE;
    }
    ok = rh_write_file_atomic(target_xml_path, xml, strlen(xml), error);
    g_free(xml);
    if (!ok) {
        g_free(profile_name);
        return FALSE;
    }
    if (out_profile_name != NULL) {
        *out_profile_name = profile_name;
    } else {
        g_free(profile_name);
    }
    return TRUE;
}
