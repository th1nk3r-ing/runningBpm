package com.runbeat.pro;

import android.content.Context;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Process;

import com.runbeat.audio.CadenceNative;
import com.runbeat.audio.Logx;

import java.util.Locale;

/**
 * 加速度采集壳层 — 只负责注册传感器、转发样本、按实际间隔校准采样率并汇总日志。
 * 检测算法与统计全部在 native 的 CadenceDetector 中。
 */
final class CadenceSensor implements SensorEventListener {

    private static final String TAG = "RunBeat-Cadence";
    private static final int SAMPLE_PERIOD_US = 5000;   // 请求 200Hz
    private static final double REQUESTED_HZ = 200.0;
    private static final double MIN_HZ = 50.0;
    private static final double MAX_HZ = 2000.0;
    private static final long NANOS_PER_SEC = 1_000_000_000L;

    private final SensorManager sensorManager;
    private final Sensor accelerometer;

    private final Object callbackLock = new Object();

    private HandlerThread thread;
    private Handler handler;
    private volatile boolean running;
    private boolean failed;

    private long rateWindowStartNs;
    private int rateSamples;
    private double actualHz;
    /** native 当前实际生效的采样率；只有 setSampleRate 真正生效后才更新。 */
    private double calibratedHz = REQUESTED_HZ;
    private boolean rateCalibrated;
    private boolean lastTracking;
    private long lastLogNs;

    CadenceSensor(Context context) {
        sensorManager = (SensorManager) context.getSystemService(Context.SENSOR_SERVICE);
        accelerometer = sensorManager == null
                ? null
                : sensorManager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
    }

    boolean isSupported() {
        return sensorManager != null && accelerometer != null && CadenceNative.isAvailable();
    }

    void start() {
        if (running || failed) return;
        if (!isSupported()) {
            failed = true;
            Logx.e(TAG, "accelerometer unavailable — cadence disabled");
            return;
        }
        rateWindowStartNs = 0;
        rateSamples = 0;

        thread = new HandlerThread("runbeat-cadence", Process.THREAD_PRIORITY_DISPLAY);
        thread.start();
        handler = new Handler(thread.getLooper());
        if (!sensorManager.registerListener(this, accelerometer, SAMPLE_PERIOD_US, handler)) {
            failed = true;
            Logx.e(TAG, "sensor register failed requestedHz=" + (int) REQUESTED_HZ);
            thread.quitSafely();
            thread = null;
            handler = null;
            return;
        }
        running = true;
        Logx.i(TAG, "sensor started requestedHz=" + (int) REQUESTED_HZ);
    }

    void stop() {
        if (!running) return;
        running = false;
        if (handler != null) handler.removeCallbacksAndMessages(null);
        // 等待已进入的回调完成后才返回，确保随后的 reset 不会被在途样本污染。
        synchronized (callbackLock) {
        }
        sensorManager.unregisterListener(this, accelerometer);
        if (thread != null) {
            thread.quitSafely();
            try {
                thread.join(200);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
            thread = null;
        }
        handler = null;
        lastTracking = false;
        Logx.i(TAG, "sensor stopped");
    }

    @Override
    public void onSensorChanged(SensorEvent event) {
        synchronized (callbackLock) {
            if (!running || event.sensor.getType() != Sensor.TYPE_ACCELEROMETER) return;
            final long ts = event.timestamp;
            final boolean tracking = CadenceNative.push(
                    event.values[0], event.values[1], event.values[2], ts);
            trackSampleRate(ts);
            logSummary(ts, tracking);
        }
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) {}

    /** 前 1 秒按实际平均间隔估计采样率，偏差超过 20% 时让 native 重算带通。 */
    private void trackSampleRate(long ts) {
        if (rateWindowStartNs == 0 || ts <= rateWindowStartNs) {
            rateWindowStartNs = ts;
            rateSamples = 0;
            return;
        }
        ++rateSamples;
        final long span = ts - rateWindowStartNs;
        if (span < NANOS_PER_SEC) return;

        actualHz = rateSamples * (double) NANOS_PER_SEC / span;
        final boolean inRange = actualHz >= MIN_HZ && actualHz <= MAX_HZ;
        if (!rateCalibrated) {
            rateCalibrated = true;
            if (!inRange) {
                Logx.w(TAG, String.format(Locale.US,
                        "rate ignored out of range actual=%.1f", actualHz));
            } else if (Math.abs(actualHz - calibratedHz) > calibratedHz * 0.2) {
                CadenceNative.setSampleRate(actualHz);
                Logx.w(TAG, String.format(Locale.US,
                        "rate rebalanced requested=%.1f actual=%.1f", calibratedHz, actualHz));
                calibratedHz = actualHz;
            } else {
                Logx.i(TAG, String.format(Locale.US,
                        "rate calibrated requested=%.1f actual=%.1f", calibratedHz, actualHz));
            }
        } else if (inRange && Math.abs(actualHz - calibratedHz) > calibratedHz * 0.2) {
            CadenceNative.setSampleRate(actualHz);
            Logx.w(TAG, String.format(Locale.US,
                    "rate rebalanced calibrated=%.1f actual=%.1f", calibratedHz, actualHz));
            calibratedHz = actualHz;
        }
        rateWindowStartNs = ts;
        rateSamples = 0;
    }

    /** 跟踪边界即时打点；采样行在跟踪中 1s、空闲时 5s 一次。 */
    private void logSummary(long ts, boolean tracking) {
        double[] s = null;
        if (tracking != lastTracking) {
            lastTracking = tracking;
            s = CadenceNative.snapshot();
            if (tracking) {
                Logx.i(TAG, String.format(Locale.US, "tracking acquired spm=%.1f steps=%d",
                        s[CadenceNative.CADENCE], (long) s[CadenceNative.STEPS]));
            } else {
                Logx.i(TAG, String.format(Locale.US, "tracking lost steps=%d sec=%.0f",
                        (long) s[CadenceNative.STEPS], s[CadenceNative.ACTIVE_SEC]));
            }
        }

        final long interval = tracking ? NANOS_PER_SEC : 5 * NANOS_PER_SEC;
        if (lastLogNs != 0 && ts - lastLogNs < interval) return;
        lastLogNs = ts;
        if (s == null) s = CadenceNative.snapshot();
        Logx.d(TAG, String.format(Locale.US,
                "cadence=%.1f avg=%.1f max=%.1f acc=%.2f steps=%d env=%.2f tracking=%d requestedHz=%.0f actualHz=%.0f",
                s[CadenceNative.CADENCE], s[CadenceNative.AVG], s[CadenceNative.MAX],
                s[CadenceNative.ACCURACY], (long) s[CadenceNative.STEPS], s[CadenceNative.ENVELOPE],
                tracking ? 1 : 0, REQUESTED_HZ, actualHz));
    }

    /** 收尾当前会话：有步数时写汇总日志，并重置 native 统计。 */
    static void finishSession() {
        final double[] s = CadenceNative.snapshot();
        if (s[CadenceNative.STEPS] > 0) {
            Logx.i(TAG, String.format(Locale.US,
                    "session avg=%.1f max=%.1f acc=%.2f steps=%d sec=%.0f",
                    s[CadenceNative.AVG], s[CadenceNative.MAX], s[CadenceNative.ACCURACY],
                    (long) s[CadenceNative.STEPS], s[CadenceNative.ACTIVE_SEC]));
        }
        CadenceNative.reset();
    }
}
