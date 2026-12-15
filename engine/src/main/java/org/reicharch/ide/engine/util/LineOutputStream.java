/*
 * reichide engine — line framing OutputStream.
 *
 * Responsibility: adapt Gradle's OutputStream stdout/stderr into UTF-8 lines
 * for `gradle.output` events. Handles CRLF and partial multi-byte writes by
 * buffering raw bytes until '\n' before decoding; close() flushes a final
 * unterminated line. Empty lines are dropped to keep the UI console compact.
 */
package org.reicharch.ide.engine.util;

import java.io.ByteArrayOutputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.function.Consumer;

/** Turns a byte stream into complete UTF-8 text lines. */
public final class LineOutputStream extends OutputStream {
    private final Consumer<String> lineConsumer;
    private final ByteArrayOutputStream buffer = new ByteArrayOutputStream(256);
    private boolean closed;

    public LineOutputStream(Consumer<String> lineConsumer) {
        this.lineConsumer = lineConsumer;
    }

    private void emitBuffer() {
        byte[] bytes = buffer.toByteArray();
        buffer.reset();
        int length = bytes.length;
        if (length > 0 && bytes[length - 1] == '\r') {
            length--;
        }
        if (length == 0) {
            return;
        }
        String line = new String(bytes, 0, length, StandardCharsets.UTF_8);
        if (!line.isEmpty()) {
            lineConsumer.accept(line);
        }
    }

    @Override
    public synchronized void write(int b) {
        if (closed) {
            return;
        }
        if (b == '\n') {
            emitBuffer();
        } else {
            buffer.write(b);
        }
    }

    @Override
    public synchronized void write(byte[] b, int off, int len) {
        if (closed || b == null || len <= 0) {
            return;
        }
        int end = off + len;
        for (int i = off; i < end; i++) {
            byte value = b[i];
            if (value == '\n') {
                emitBuffer();
            } else {
                buffer.write(value);
            }
        }
    }

    @Override
    public synchronized void close() {
        if (!closed) {
            emitBuffer();
            closed = true;
        }
    }
}
