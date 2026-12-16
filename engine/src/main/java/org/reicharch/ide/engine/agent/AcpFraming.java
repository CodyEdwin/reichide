/*
 * reichide engine — ACP newline-delimited JSON framing.
 *
 * Responsibility: read/write Agent Client Protocol messages, which are one
 * UTF-8 JSON object per `\n`-terminated line on stdio (unlike LSP's
 * Content-Length headers). Pure stream helpers with a bounded line size so a
 * broken peer cannot exhaust engine memory; unit-tested directly.
 */
package org.reicharch.ide.engine.agent;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

/** Line framing for ACP JSON-RPC over stdio. */
public final class AcpFraming {
    private static final int MAX_LINE_BYTES = 16 * 1024 * 1024;

    private AcpFraming() {
    }

    /**
     * Read one line (without the trailing LF/CRLF), or null on clean EOF
     * before any byte of a new line. Throws IOException when the line exceeds
     * the safety limit so the connection can close instead of growing
     * unbounded.
     */
    public static String readLine(InputStream in) throws IOException {
        ByteArrayOutputStream buf = new ByteArrayOutputStream(4096);
        while (true) {
            int b = in.read();
            if (b < 0) {
                if (buf.size() == 0) {
                    return null;
                }
                break;
            }
            if (b == '\n') {
                break;
            }
            if (buf.size() >= MAX_LINE_BYTES) {
                throw new IOException("ACP line exceeds " + MAX_LINE_BYTES
                        + " bytes");
            }
            buf.write(b);
        }
        byte[] bytes = buf.toByteArray();
        int length = bytes.length;
        if (length > 0 && bytes[length - 1] == '\r') {
            length--;
        }
        return new String(bytes, 0, length, StandardCharsets.UTF_8);
    }

    /** Write one compact JSON body followed by LF; caller synchronises. */
    public static void writeLine(OutputStream out, String json) throws IOException {
        out.write(json.getBytes(StandardCharsets.UTF_8));
        out.write('\n');
        out.flush();
    }
}
