package com.runbeat.pro;

import com.runbeat.audio.Logx;

import java.util.Formatter;
import java.util.Locale;

/** 原始加速度文本批量缓冲；按批调用 Logx 写入 runbeat.log。 */
final class CadenceRawRecorder {

    private static final String TAG = "RunBeat-Cadence";
    private static final int MAX_CHUNK_CHARS = 2048;

    private final StringBuilder buffer = new StringBuilder(MAX_CHUNK_CHARS + 64);
    private final Formatter formatter = new Formatter(buffer, Locale.US);
    private boolean active;
    private long samples;
    private long bytes;

    void open() {
        if (active) return;
        active = true;
        buffer.setLength(0);
        samples = 0;
        bytes = 0;
        Logx.i(TAG, "raw capture started file=runbeat.log samples=0 bytes=0");
    }

    void close() {
        if (!active) return;
        flushChunk();
        Logx.i(TAG, "raw capture stopped file=runbeat.log samples=" + samples + " bytes=" + bytes);
        active = false;
        buffer.setLength(0);
        samples = 0;
        bytes = 0;
    }

    void write(long tsNs, float x, float y, float z) {
        if (!active) return;
        final int start = buffer.length();
        formatter.format("%d,%.4f,%.4f,%.4f;", tsNs, x, y, z);
        bytes += buffer.length() - start;
        samples++;
        if (buffer.length() >= MAX_CHUNK_CHARS) flushChunk();
    }

    private void flushChunk() {
        if (buffer.length() == 0) return;
        Logx.d(TAG, "cadence_raw " + buffer);
        buffer.setLength(0);
    }
}
