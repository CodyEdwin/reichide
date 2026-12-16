/*
 * reichide/ui/theme.h — central color palette and application CSS.
 *
 * Responsibility: one source of truth for the IDE's dark hacker theme and
 * settings-driven typography. Editor tags/gutter read RhThemeColors; the
 * application calls rh_theme_apply_css() at startup and whenever settings are
 * applied so every widget (including future panels) stays consistent.
 */
#ifndef REICHIDE_UI_THEME_H
#define REICHIDE_UI_THEME_H

#include "reichide/core/settings.h"

typedef struct {
    const char *app_bg;
    const char *panel_bg;
    const char *bar_bg;
    const char *border;
    const char *fg;
    const char *dim;
    const char *accent;
    const char *editor_bg;
    const char *editor_fg;
    const char *editor_gutter_bg;
    const char *editor_gutter_fg;
    const char *editor_gutter_active_fg;
    const char *editor_current_line;
    const char *editor_bracket_bg;
    const char *editor_bracket_fg;
    const char *syntax_keyword;
    const char *syntax_string;
    const char *syntax_char;
    const char *syntax_comment;
    const char *syntax_number;
    const char *syntax_annotation;
    const char *syntax_type;
    const char *syntax_method;
    const char *syntax_parameter;
    const char *syntax_variable;
} RhThemeColors;

/* Static palette; never NULL, caller does not free. */
const RhThemeColors *rh_theme_colors(void);

/* Install/refresh the application-wide GtkCssProvider (single provider reused
 * across calls so repeated Apply never stacks providers). */
void rh_theme_apply_css(const RhSettings *settings);

#endif /* REICHIDE_UI_THEME_H */
