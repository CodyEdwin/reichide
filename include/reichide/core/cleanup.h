/*
 * reichide/core/cleanup.h — editor save-action text transformations.
 *
 * Responsibility: pure, lossless transforms used by format/cleanup on save
 * and the "Format edited lines / trim trailing whitespace" actions: trim
 * trailing spaces/tabs per line, ensure a final newline, convert line endings,
 * and compute changed line ranges so only edited lines can be formatted.
 */
#ifndef REICHIDE_CORE_CLEANUP_H
#define REICHIDE_CORE_CLEANUP_H

#include <glib.h>

/* Remove trailing spaces/tabs before each line ending; returns a new string. */
char *rh_cleanup_trim_trailing_whitespace(const char *text);

/* Ensure @text ends with a line feed (empty text stays empty). New string. */
char *rh_cleanup_ensure_final_newline(const char *text);

/* Normalize all line endings to @eol ("\n" or "\r\n" or "\r"). New string. */
char *rh_cleanup_convert_eol(const char *text, const char *eol);

/* Detect the dominant line ending ("\r\n" or "\n"; default "\n"). Borrowed
 * static string. */
const char *rh_cleanup_detect_eol(const char *text);

/* Return a newly allocated copy of the selected line range (1-based inclusive)
 * of @text, used for "Format Selection" / edited-lines formatting. */
char *rh_cleanup_line_range(const char *text, int first_line, int last_line);

#endif /* REICHIDE_CORE_CLEANUP_H */
