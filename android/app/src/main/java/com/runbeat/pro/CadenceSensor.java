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

/** 此类只做采集、采样率校准与日志壳层；检测与统计在 native CadenceDetector。 */
final class CadenceSensor {

    private static final String TAG = "RunBeat-Cadence";
    static final double REQUESTED_HZ = 200.0;
    private static final int SAMPLE_PERIOD_US = (int) (1_000_000L / REQUESTED_HZ);
    private static final double MIN_HZ = 50.0;
    private static final double MAX_HZ = 2000.0;
    private static final double RATE_TOLERANCE = 0.02;
    private static final long NANOS_PER_SEC = 1_000_000_000L;

    private final SensorManager sensorManager;
    private final Sensor accelerometer;
    private final PreferencesManager preferences;
    private final CadenceRawRecorder rawRecorder;

    private final Object callbackLock = new Object();

    private final class SessionListener implements SensorEventListener {
        private final int session;

        SessionListener(int session) {
            this.session = session;
        }

        @Override
        public void onSensorChanged(SensorEvent event) {
            handleSensorChanged(session, event);
        }

        @Override
        public void onAccuracyChanged(Sensor sensor, int accuracy) {}
    }

    private HandlerThread thread;
    private Handler handler;
    private SensorEventListener listener;
    private int generation;
    private volatile boolean running;
    private boolean failed;
    private boolean sessionStartLogged;
    private volatile boolean rawCaptureEnabled;
    private boolean rawCaptureAttempted;

    private long rateWindowStartNs;
    private long rateLastNs;
    private int rateSamples;
    private double actualHz;
    /** native 当前实际生效的采样率；只有 setSampleRate 真正生效后才更新。 */
    private double calibratedHz = REQUESTED_HZ;
    private boolean rateCalibrated;
    private boolean lastTracking;
    private long lastLogNs;

    CadenceSensor(Context context, PreferencesManager preferences) {
        this.preferences = preferences;
        sensorManager = (SensorManager) context.getSystemService(Context.SENSOR_SERVICE);
        accelerometer = sensorManager == null
                ? null
                : sensorManager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
        rawRecorder = new CadenceRawRecorder();
    }

    void setRawCaptureEnabled(boolean enabled) {
        rawCaptureEnabled = enabled;
        if (!enabled) {
            synchronized (callbackLock) {
                rawCaptureAttempted = false;
                rawRecorder.close();
            }
        }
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
        rateLastNs = 0;
        rateSamples = 0;
        actualHz = 0.0;
        lastLogNs = 0;
        lastTracking = false;
        rawCaptureEnabled = preferences.getLogToFile();
        rawCaptureAttempted = false;

        final int session = ++generation;
        final HandlerThread newThread = new HandlerThread(
                "runbeat-cadence", Process.THREAD_PRIORITY_DISPLAY);
        newThread.start();
        final Handler newHandler = new Handler(newThread.getLooper());
        final SensorEventListener newListener = new SessionListener(session);
        if (!sensorManager.registerListener(
                newListener, accelerometer, SAMPLE_PERIOD_US, newHandler)) {
            failed = true;
            Logx.e(TAG, "sensor register failed requestedHz=" + (int) REQUESTED_HZ);
            newThread.quitSafely();
            return;
        }
        if (!sessionStartLogged) {
            sessionStartLogged = true;
            Logx.i(TAG, "sensor session start requestedHz=" + (int) REQUESTED_HZ);
        }
        Logx.i(TAG, "sensor started requestedHz=" + (int) REQUESTED_HZ);
        synchronized (callbackLock) {
            thread = newThread;
            handler = newHandler;
            listener = newListener;
            running = true;
        }
    }

    void stop() {
        if (!running) return;
        final HandlerThread oldThread;
        final Handler oldHandler;
        final SensorEventListener oldListener;
        synchronized (callbackLock) {
            running = false;
            ++generation;
            rawCaptureAttempted = false;
            rawRecorder.close();
            oldThread = thread;
            oldHandler = handler;
            oldListener = listener;
            thread = null;
            handler = null;
            listener = null;
        }
        if (oldHandler != null) oldHandler.removeCallbacksAndMessages(null);
        if (oldListener != null) sensorManager.unregisterListener(oldListener, accelerometer);
        if (oldThread != null) oldThread.quitSafely();
        lastTracking = false;
        Logx.i(TAG, "sensor stopped");
    }

    private void handleSensorChanged(int session, SensorEvent event) {
        synchronized (callbackLock) {
            if (!running || session != generation
                    || event.sensor.getType() != Sensor.TYPE_ACCELEROMETER) {
                return;
            }
            final long ts = event.timestamp;
            if (ts <= 0) return;
            CadenceNative.push(event.values[0], event.values[1], event.values[2], ts);
            trackSampleRate(ts);
            final boolean tracking = CadenceNative.snapshot()[CadenceNative.TRACKING] != 0.0;
            logSummary(ts, tracking);
            if (rawCaptureEnabled) {
                if (!rawCaptureAttempted) {
                    rawCaptureAttempted = true;
                    rawRecorder.open();
                }
                rawRecorder.write(ts, event.values[0], event.values[1], event.values[2]);
            } else if (rawCaptureAttempted) {
                rawCaptureAttempted = false;
                rawRecorder.close();
            }
        }
    }

    /** 按 1 秒窗口的实际平均间隔估计采样率；首次偏差超 2% 时校准并切换 native 采样率，之后偏差超限时重算带通；相邻样本间隔超过 3 倍当前标称周期时丢弃当前窗口重新计窗。 */
    private void trackSampleRate(long ts) {
        if (rateWindowStartNs == 0 || ts <= rateWindowStartNs) {
            rateWindowStartNs = ts;
            rateLastNs = ts;
            rateSamples = 0;
            return;
        }
        if (ts - rateLastNs > 3.0 * NANOS_PER_SEC / calibratedHz) {
            // 采集断档会拉低窗口均值，丢弃窗口避免误校准。
            rateWindowStartNs = ts;
            rateLastNs = ts;
            rateSamples = 0;
            return;
        }
        rateLastNs = ts;
        ++rateSamples;
        final long span = ts - rateWindowStartNs;
        if (span < NANOS_PER_SEC) return;

        actualHz = rateSamples * (double) NANOS_PER_SEC / span;
        final boolean inRange = actualHz >= MIN_HZ && actualHz <= MAX_HZ;
        if (!rateCalibrated) {
            if (!inRange) {
                Logx.w(TAG, String.format(Locale.US,
                        "rate ignored out of range actual=%.1f", actualHz));
            } else {
                rateCalibrated = true;
                final double requestedHz = calibratedHz;
                if (Math.abs(actualHz - calibratedHz) > calibratedHz * RATE_TOLERANCE) {
                    CadenceNative.setSampleRate(actualHz);
                    calibratedHz = actualHz;
                }
                Logx.i(TAG, String.format(Locale.US,
                        "rate calibrated requested=%.1f actual=%.1f", requestedHz, actualHz));
            }
        } else if (inRange && Math.abs(actualHz - calibratedHz) > calibratedHz * RATE_TOLERANCE) {
            CadenceNative.setSampleRate(actualHz);
            Logx.w(TAG, String.format(Locale.US,
                    "rate rebalanced calibrated=%.1f actual=%.1f", calibratedHz, actualHz));
            calibratedHz = actualHz;
        } else if (!inRange) {
            Logx.w(TAG, String.format(Locale.US,
                    "rate ignored out of range actual=%.1f", actualHz));
        }
        rateWindowStartNs = ts;
        rateSamples = 0;
    }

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
                "cadence=%.1f avg=%.1f max=%.1f acc=%.2f steps=%d env=%.2f tracking=%d requestedHz=%.0f actualHz=%.0f trackedSteps=%d",
                s[CadenceNative.CADENCE], s[CadenceNative.AVG], s[CadenceNative.MAX],
                s[CadenceNative.ACCURACY], (long) s[CadenceNative.STEPS], s[CadenceNative.ENVELOPE],
                tracking ? 1 : 0, REQUESTED_HZ, actualHz,
                (long) s[CadenceNative.TRACKED_STEPS]));
    }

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
