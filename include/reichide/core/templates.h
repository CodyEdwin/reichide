/*
 * reichide/core/templates.h — Surround With code templates.
 *
 * Responsibility: pure, UI-independent description and expansion of the
 * "Surround With" templates offered for the current selection (or current
 * line): if / if-else / for / for-each / while / do-while / try-catch /
 * try-with-resources / synchronized / block. Expansion re-indents the selected
 * lines by one indent unit inside the new block and produces snippet-style
 * placeholder stops compatible with RhSnippetResult.
 *
 * Ownership: rh_surround_build fills @out (caller frees with
 * rh_snippet_result_clear()). Template metadata strings are static/borrowed.
 */
#ifndef REICHIDE_CORE_TEMPLATES_H
#define REICHIDE_CORE_TEMPLATES_H

#include <glib.h>

#include "reichide/core/snippet.h"

guint rh_surround_template_count(void);
const char *rh_surround_template_id(guint index);
const char *rh_surround_template_label(guint index);
const char *rh_surround_template_detail(guint index);

/* Build the replacement text for @template_id around @selected_text.
 * @selected_text is the full source selection (typically complete lines with
 * their original leading indentation). @base_indent is the whitespace prefix
 * of the first selected line; @indent_unit is inserted for one extra nesting
 * level. Returns FALSE for an unknown template id or NULL @out. */
gboolean rh_surround_build(const char *template_id,
                           const char *selected_text,
                           const char *base_indent,
                           const char *indent_unit,
                           RhSnippetResult *out);

#endif /* REICHIDE_CORE_TEMPLATES_H */
