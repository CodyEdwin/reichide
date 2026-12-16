/*
 * reichide/core/argv.h — shell-like argv tokenizer without shell execution.
 *
 * Responsibility: split user-entered command strings (Gradle arguments,
 * task lists) into tokens using whitespace separation, single quotes
 * (literal), double quotes (backslash escapes \" and \\), and backslash
 * escaping outside quotes. No variable expansion, globbing or command
 * execution ever occurs.
 *
 * Threading: pure functions, no globals.
 * Ownership: returns a GPtrArray of newly allocated char* tokens (free func
 * g_free); caller releases it with g_ptr_array_unref(). NULL is returned and
 * @error filled with G_IO_ERROR_INVALID_ARGUMENT on an unterminated quote.
 */
#ifndef REICHIDE_CORE_ARGV_H
#define REICHIDE_CORE_ARGV_H

#include <glib.h>

GPtrArray *rh_argv_split(const char *text, GError **error);

#endif /* REICHIDE_CORE_ARGV_H */
