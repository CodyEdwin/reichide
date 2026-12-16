/*
 * reichide/core/markdown.h — hover documentation rendering helpers.
 *
 * Responsibility: turn LSP markdown/Javadoc strings into safe Pango markup
 * for the editor's hover/signature popups. The converter escapes XML first,
 * then handles fenced and inline code, inline emphasis, headings, list
 * bullets, links, Javadoc inline tags and a small set of HTML layout tags
 * that jdtls emits in documentation. Output is deterministic and never emits
 * unescaped user text.
 */
#ifndef REICHIDE_CORE_MARKDOWN_H
#define REICHIDE_CORE_MARKDOWN_H

#include <glib.h>

/* Convert @markdown to Pango markup (caller frees). NULL is treated as "". */
char *rh_markdown_to_pango(const char *markdown);

/* Convert @markdown to readable plain text (caller frees). */
char *rh_markdown_to_plain(const char *markdown);

#endif /* REICHIDE_CORE_MARKDOWN_H */
