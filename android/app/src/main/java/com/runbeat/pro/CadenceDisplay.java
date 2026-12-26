package com.runbeat.pro;

import android.content.Context;

import androidx.core.content.ContextCompat;

import java.util.Locale;

final class CadenceDisplay {

    private CadenceDisplay() {}

    static int deltaColor(Context context, long delta, int accentColor) {
        final long abs = Math.abs(delta);
        if (abs <= 3) return accentColor;
        if (abs <= 6) return ContextCompat.getColor(context, R.color.cadence_warn);
        return ContextCompat.getColor(context, R.color.cadence_bad);
    }

    static String signedDelta(long delta) {
        return String.format(Locale.US, "%+d", delta);
    }

    static String stepsText(Context context, long steps) {
        return context.getString(R.string.label_steps_fmt,
                String.format(Locale.getDefault(), "%,d", steps));
    }

    static String targetText(double target) {
        return String.format(Locale.US, "%.1f", target);
    }
}
