/*
 * reichide engine — LSP base-protocol framing.
 *
 * Responsibility: read/write the Language Server Protocol / base protocol
 * frame format (HTTP-like headers terminated by CRLFCRLF followed by exactly
 * Content-Length bytes of UTF-8 JSON). Pure stream functions, no process
 * lifecycle or JSON semantics; unit-tested directly.
 */
package org.reicharch.ide.engine.lsp;

import java.io.ByteArrayOutputStream;
import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Locale;

/** Content-Length framing for JSON-RPC over stdio. */
public final class LspFraming {
    private static final int MAX_HEADER_BYTES = 64 * 1024;
    private static final int MAX_CONTENT_BYTES = 64 * 1024 * 1024;

    private LspFraming() {
    }

    /** Read one complete message body, or null on clean EOF before a frame. */
    public static byte[] readMessage(InputStream in) throws IOException {
        int contentLength = -1;
        boolean sawHeader = false;
        while (true) {
            String line = readHeaderLine(in);
            if (line == null) {
                if (!sawHeader) {
                    return null; // clean EOF between frames
                }
                throw new EOFException("truncated LSP header");
            }
            if (line.isEmpty()) {
                break; // end of header block
            }
            sawHeader = true;
            int colon = line.indexOf(':');
            if (colon <= 0) {
                continue; // tolerate unknown malformed header lines
            }
            String name = line.substring(0, colon).trim().toLowerCase(Locale.ROOT);
            String value = line.substring(colon + 1).trim();
            if (name.equals("content-length")) {
                try {
                    contentLength = Integer.parseInt(value);
                } catch (NumberFormatException e) {
                    throw new IOException("invalid Content-Length: " + value);
                }
            }
        }
        if (contentLength < 0) {
            throw new IOException("LSP message missing Content-Length");
        }
        if (contentLength > MAX_CONTENT_BYTES) {
            throw new IOException("LSP message too large: " + contentLength);
        }
        byte[] body = new byte[contentLength];
        int offset = 0;
        while (offset < contentLength) {
            int n = in.read(body, offset, contentLength - offset);
            if (n < 0) {
                throw new EOFException("truncated LSP body");
            }
            offset += n;
        }
        return body;
    }

    /** Read one CRLF/LF-terminated header line without the terminator. */
    private static String readHeaderLine(InputStream in) throws IOException {
        ByteArrayOutputStream buf = new ByteArrayOutputStream();
        while (true) {
            int b = in.read();
            if (b < 0) {
                return buf.size() == 0 ? null : buf.toString(StandardCharsets.UTF_8);
            }
            if (b == '\n') {
                byte[] bytes = buf.toByteArray();
                int length = bytes.length;
                if (length > 0 && bytes[length - 1] == '\r') {
                    length--;
                }
                return new String(bytes, 0, length, StandardCharsets.UTF_8);
            }
            if (buf.size() >= MAX_HEADER_BYTES) {
                throw new IOException("LSP header line too long");
            }
            buf.write(b);
        }
    }

    /** Write one JSON body with Content-Length header; caller synchronises. */
    public static void writeMessage(OutputStream out, byte[] utf8Json)
            throws IOException {
        byte[] header = ("Content-Length: " + utf8Json.length + "\r\n\r\n")
                .getBytes(StandardCharsets.US_ASCII);
        out.write(header);
        out.write(utf8Json);
        out.flush();
    }
}
