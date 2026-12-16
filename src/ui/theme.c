/*
 * reichide/ui/theme.c — palette + GtkCssProvider management.
 */
#include "reichide/ui/theme.h"

#include <gtk/gtk.h>
#include <string.h>

static const RhThemeColors COLORS = {
    .app_bg = "#08040f",
    .panel_bg = "#0d0618",
    .bar_bg = "#0a0512",
    .border = "#3b1d5c",
    .fg = "#c9ffdd",
    .dim = "#7f9b8c",
    .accent = "#7b2cbf",
    .editor_bg = "#0a0512",
    .editor_fg = "#d7dde5",
    .editor_gutter_bg = "#07030d",
    .editor_gutter_fg = "#5b6678",
    .editor_gutter_active_fg = "#c9ffdd",
    .editor_current_line = "#141024",
    .editor_bracket_bg = "#3b1d5c",
    .editor_bracket_fg = "#ffffff",
    .syntax_keyword = "#c792ea",
    .syntax_string = "#a5e075",
    .syntax_char = "#b5e08a",
    .syntax_comment = "#6b7a8f",
    .syntax_number = "#f6a465",
    .syntax_annotation = "#ffd580",
    .syntax_type = "#ffcb6b",
    .syntax_method = "#82aaff",
    .syntax_parameter = "#fdcd6d",
    .syntax_variable = "#89ddff",
};

static GtkCssProvider *app_provider;

const RhThemeColors *rh_theme_colors(void) {
    return &COLORS;
}

/* Strip characters that could break out of a CSS string in font_family. */
static char *safe_font_family(const char *family) {
    GString *out = g_string_new(NULL);
    if (family != NULL) {
        for (const char *p = family; *p != '\0'; p++) {
            if (*p == '"' || *p == '\'' || *p == ';' || *p == '{' ||
                *p == '}' || *p == '\n' || *p == '\r') {
                continue;
            }
            g_string_append_c(out, *p);
        }
    }
    if (out->len == 0) {
        g_string_append(out, "JetBrainsMono Nerd Font");
    }
    return g_string_free(out, FALSE);
}

void rh_theme_apply_css(const RhSettings *settings) {
    const RhThemeColors *c = &COLORS;
    GtkSettings *gtk_settings = gtk_settings_get_default();
    if (gtk_settings != NULL) {
        g_object_set(gtk_settings, "gtk-interface-color-scheme",
                     GTK_INTERFACE_COLOR_SCHEME_DARK, NULL);
    }
    char *family = safe_font_family(
        settings != NULL ? rh_settings_get_font_family(settings) : NULL);
    int font_size = settings != NULL ? rh_settings_get_font_size(settings) : 12;
    char *css = g_strdup_printf(
        "* { -gtk-icon-style: symbolic; }\n"
        "window, window.csd, window.solid-csd, .rh-app { background-color: %s; color: %s; }\n"
        ".titlebar, headerbar, windowhandle, .rh-bar { background-color: %s; color: %s;"
        "  border-bottom: 1px solid %s; box-shadow: none; }\n"
        "windowtitle { color: %s; font-weight: 600; }\n"
        "windowcontrols button, headerbar button, .titlebar button {"
        "  background: transparent; border: none; color: %s;"
        "  min-height: 24px; min-width: 24px; padding: 2px 7px; }\n"
        "windowcontrols button:hover, headerbar button:hover,"
        "  .titlebar button:hover { background-color: %s; color: #ffffff; }\n"
        "menubar, .rh-menubar { background-color: %s; color: %s; padding: 0 4px; }\n"
        "menubar > item, .rh-menubar > item { color: %s; padding: 4px 8px; }\n"
        "menubar > item:hover, .rh-menubar > item:hover { background-color: %s;"
        "  color: #ffffff; border-radius: 4px; }\n"
        "popover, popover.menu, popover.background { background-color: %s;"
        "  color: %s; border: 1px solid %s; }\n"
        "popover modelbutton:hover { background-color: %s; color: #ffffff; }\n"
        "notebook, notebook > header { background-color: %s; }\n"
        "notebook > header tab { color: %s; padding: 2px 5px; min-height: 0;"
        "  min-width: 0; }\n"
        "notebook > header tab:checked { color: %s; background-color: %s;"
        "  border-bottom: 2px solid %s; }\n"
        "paned > separator { background-color: %s; min-width: 1px; min-height: 1px; }\n"
        ".rh-sidebar { background-color: %s; color: %s; }\n"
        ".rh-sidebar row { padding: 3px 4px; border-radius: 4px; }\n"
        ".rh-sidebar row:selected { background-color: %s; color: #ffffff; }\n"
        ".rh-status { background-color: %s; color: %s;"
        "  border-top: 1px solid %s; padding: 3px 8px; font-size: 11px; }\n"
        ".rh-status label { color: %s; }\n"
        ".rh-editor { background-color: %s; }\n"
        ".rh-gutter { background-color: %s; }\n"
        ".rh-editor-view { background-color: %s; color: %s;"
        "  caret-color: #3ddc84; font-family: \"%s\", monospace;"
        "  font-size: %dpx; }\n"
        ".rh-editor-view text selection { background-color: %s; color: #ffffff; }\n"
        ".rh-hover, popover.rh-hover { background-color: %s; color: %s;"
        "  border: 1px solid %s; }\n"
        ".rh-hover label { color: %s; font-size: 11px; }\n"
        ".rh-output { background-color: %s; color: %s;"
        "  font-family: \"%s\", monospace; font-size: 11px; padding: 6px; }\n"
        "button { background-color: %s; color: %s; border: 1px solid %s;"
        "  border-radius: 6px; padding: 4px 10px; }\n"
        "button:hover { background-color: %s; color: #ffffff; }\n"
        "entry, spinbutton { background-color: %s; color: %s;"
        "  border: 1px solid %s; border-radius: 6px; padding: 4px 6px; }\n"
        "label.dim-label { color: %s; }\n",
        c->app_bg, c->fg,
        c->bar_bg, c->fg, c->border,
        c->fg, c->fg, c->accent,
        c->bar_bg, c->fg,
        c->fg, c->accent,
        c->panel_bg, c->fg, c->border,
        c->accent,
        c->panel_bg,
        c->dim, c->fg, c->panel_bg, c->accent,
        c->border,
        c->panel_bg, c->fg,
        c->accent,
        c->bar_bg, c->dim, c->border, c->dim,
        c->editor_bg,
        c->editor_gutter_bg,
        c->editor_bg, c->editor_fg, family, font_size,
        c->accent,
        c->panel_bg, c->fg, c->border, c->fg,
        c->editor_bg, c->editor_fg, family,
        c->panel_bg, c->fg, c->border,
        c->accent,
        c->editor_bg, c->editor_fg, c->border,
        c->dim);
    g_free(family);
    char *agent_css = g_strdup_printf(
        ".rh-agent { background-color: %s; color: %s; }\n"
        ".rh-agent-header { background-color: %s; color: %s;"
        "  border-bottom: 1px solid %s; }\n"
        ".rh-agent-title { font-weight: 600; color: %s; }\n"
        ".rh-agent-scroll, .rh-agent-transcript { background-color: %s; }\n"
        ".rh-agent-role { color: %s; font-size: 10px; font-weight: 600; }\n"
        ".rh-agent-note { color: %s; font-size: 11px; }\n"
        ".rh-agent-error { color: #e05a5a; font-size: 11px; }\n"
        ".rh-agent-assistant { padding: 2px 6px; }\n"
        ".rh-agent-thought { padding: 1px 6px; }\n"
        ".rh-agent-thought-text { color: %s; font-style: italic;"
        "  font-size: 11px; }\n"
        ".rh-agent-text { color: %s; font-size: 12px; }\n"
        ".rh-agent-user { background-color: %s; border: 1px solid %s;"
        "  border-radius: 6px; padding: 5px 6px; margin: 2px 6px; }\n"
        ".rh-agent-tool { background-color: %s; border: 1px solid %s;"
        "  border-radius: 6px; padding: 5px 6px; margin: 3px 6px; }\n"
        ".rh-agent-tool-title { font-weight: 600; color: %s; font-size: 11px; }\n"
        ".rh-agent-permission { background-color: %s; border: 1px solid #f6a465;"
        "  border-radius: 6px; padding: 6px; margin: 4px 6px; }\n"
        ".rh-agent-input-frame { border: 1px solid %s; border-radius: 6px;"
        "  background-color: %s; }\n"
        ".rh-agent-input { background-color: %s; color: %s;"
        "  font-family: monospace; font-size: 12px; padding: 4px; }\n"
        ".rh-agent-usage { color: %s; font-size: 10px; }\n"
        ".rh-agent-small-button { padding: 2px 8px; font-size: 11px; }\n"
        ".rh-agent button { padding: 3px 8px; font-size: 11px; }\n",
        c->panel_bg, c->fg,
        c->bar_bg, c->fg, c->border,
        c->fg,
        c->editor_bg,
        c->dim,
        c->dim,
        c->dim,
        c->editor_fg,
        c->panel_bg, c->border,
        c->panel_bg, c->border,
        c->fg,
        c->panel_bg,
        c->border, c->editor_bg,
        c->editor_bg, c->editor_fg,
        c->dim);
    char *dialog_css = g_strdup_printf(
        ".rh-dialog-list { background-color: %s; color: %s; }\n"
        ".rh-dialog-list row { padding: 2px 4px; border-radius: 4px; }\n"
        ".rh-dialog-list row:selected { background-color: %s; color: #ffffff; }\n"
        ".rh-dialog-title { font-weight: 600; color: %s; }\n"
        ".rh-dialog-detail { color: %s; font-size: 11px; }\n"
        ".rh-dialog-error { color: #e05a5a; font-size: 11px; }\n"
        ".rh-context-item { padding: 4px 10px; font-size: 12px; min-height: 0; }\n"
        ".rh-find-button { padding: 2px 6px; font-size: 11px; min-height: 0; }\n"
        ".rh-find-status { font-size: 11px; color: %s; }\n"
        "popover.rh-find-popover { background-color: %s; border: 1px solid %s; }\n"
        ".rh-problems-summary { color: %s; font-size: 11px; }\n"
        ".rh-problems-list { background-color: %s; }\n"
        ".rh-problem-path { color: %s; font-size: 12px; font-weight: 600; }\n"
        ".rh-problem-message { color: %s; font-size: 11px; }\n"
        ".rh-problem-error { color: #e05a5a; font-size: 11px; font-weight: 700; }\n"
        ".rh-problem-warning { color: #e0a53a; font-size: 11px; font-weight: 700; }\n"
        ".rh-problem-info { color: #6fa8ff; font-size: 11px; font-weight: 700; }\n"
        ".rh-problem-hint { color: %s; font-size: 11px; font-weight: 700; }\n"
        ".rh-sidebar-notebook > header tab {"
        "  padding: 1px 3px; margin: 0; font-size: 10px; min-height: 0;"
        "  min-width: 0; }\n"
        ".rh-bottom-notebook > header tab {"
        "  padding: 4px 8px; font-size: 11px; min-height: 0; }\n",
        c->editor_bg, c->fg, c->accent, c->fg, c->dim, c->dim, c->panel_bg,
        c->border, c->dim, c->editor_bg, c->fg, c->dim, c->dim);
    char *completion_css = g_strdup_printf(
        "popover.rh-completion-popover { background-color: %s; color: %s;"
        "  border: 1px solid %s; padding: 0; }\n"
        ".rh-completion-list { background-color: %s; color: %s; }\n"
        ".rh-completion-row { padding: 0; }\n"
        ".rh-completion-row.rh-completion-selected { background-color: %s;"
        "  color: #ffffff; }\n"
        ".rh-completion-label { color: %s; font-family: monospace;"
        "  font-size: 12px; }\n"
        ".rh-completion-row.rh-completion-selected .rh-completion-label {"
        "  color: #ffffff; }\n"
        ".rh-completion-detail { color: %s; font-size: 10px; }\n"
        ".rh-completion-row.rh-completion-selected .rh-completion-detail {"
        "  color: #f0e6ff; }\n",
        c->panel_bg, c->fg, c->border, c->editor_bg, c->fg, c->accent,
        c->fg, c->dim);
    char *features_css = g_strdup_printf(
        ".rh-breadcrumb { color: %s; font-size: 11px; padding: 2px 0;"
        "  border-bottom: 1px solid %s; background-color: %s; }\n"
        ".rh-inlay-hint { color: %s; font-size: 10px; padding: 0 2px; }\n"
        ".rh-code-lens { color: %s; font-size: 10px; padding: 0 4px;"
        "  border-radius: 4px; }\n"
        ".rh-completion-doc { color: %s; font-size: 10px;"
        "  border-top: 1px solid %s; }\n"
        ".rh-completion-deprecated { opacity: 0.55; }\n"
        ".rh-problem-source, .rh-problem-code, .rh-problem-tag,"
        ".rh-problem-related { color: %s; font-size: 10px; }\n"
        ".rh-problem-quickfix { padding: 2px 8px; font-size: 10px;"
        "  min-height: 0; }\n"
        ".rh-hover-action { padding: 2px 8px; font-size: 10px;"
        "  min-height: 0; }\n"
        ".rh-toast { background-color: %s; color: %s;"
        "  border: 1px solid %s; border-radius: 8px; }\n"
        ".rh-toast label { color: %s; font-size: 12px; }\n"
        ".rh-multi-cursor { color: %s; font-size: 12px; }\n",
        c->dim, c->border, c->editor_bg, c->dim, c->accent, c->dim, c->border,
        c->dim, c->bar_bg, c->fg, c->accent, c->fg, c->accent);
    char *combined = g_strconcat(css, "\n", agent_css, "\n", dialog_css,
                                 "\n", completion_css, "\n", features_css,
                                 NULL);
    g_free(css);
    g_free(agent_css);
    g_free(dialog_css);
    g_free(completion_css);
    g_free(features_css);
    css = combined;

    if (app_provider == NULL) {
        app_provider = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(
            gdk_display_get_default(), GTK_STYLE_PROVIDER(app_provider),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    gtk_css_provider_load_from_string(app_provider, css);
    g_free(css);
}
