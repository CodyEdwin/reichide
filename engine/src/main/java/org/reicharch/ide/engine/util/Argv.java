/*
 * reichide engine — command-line argument splitting.
 *
 * Responsibility: split a user-entered argument string (settings fields such
 * as jvm_args) into argv tokens with shell-like quoting, but WITHOUT any shell
 * expansion or command execution. Supports: whitespace separation, single
 * quotes (literal), double quotes (backslash escapes \" and \\), and backslash
 * escaping outside quotes.
 */
package org.reicharch.ide.engine.util;

import java.util.ArrayList;
import java.util.List;

/** Pure, dependency-free argv tokenizer for settings strings. */
public final class Argv {
    private Argv() {
    }

    public static List<String> split(String text) {
        List<String> args = new ArrayList<>();
        if (text == null) {
            return args;
        }
        StringBuilder current = new StringBuilder();
        boolean inSingle = false;
        boolean inDouble = false;
        boolean hasToken = false;
        for (int i = 0; i < text.length(); i++) {
            char c = text.charAt(i);
            if (inSingle) {
                if (c == '\'') {
                    inSingle = false;
                } else {
                    current.append(c);
                }
                hasToken = true;
            } else if (inDouble) {
                if (c == '"') {
                    inDouble = false;
                } else if (c == '\\' && i + 1 < text.length()
                        && (text.charAt(i + 1) == '"' || text.charAt(i + 1) == '\\')) {
                    current.append(text.charAt(++i));
                } else {
                    current.append(c);
                }
                hasToken = true;
            } else if (c == '\'') {
                inSingle = true;
                hasToken = true;
            } else if (c == '"') {
                inDouble = true;
                hasToken = true;
            } else if (c == '\\' && i + 1 < text.length()) {
                current.append(text.charAt(++i));
                hasToken = true;
            } else if (Character.isWhitespace(c)) {
                if (hasToken) {
                    args.add(current.toString());
                    current.setLength(0);
                    hasToken = false;
                }
            } else {
                current.append(c);
                hasToken = true;
            }
        }
        if (inSingle || inDouble) {
            throw new IllegalArgumentException("Unterminated quote in arguments");
        }
        if (hasToken) {
            args.add(current.toString());
        }
        return args;
    }
}
