package com.phobos.emulator.util

import android.app.Activity
import android.os.Build
import android.util.Log
import android.view.Surface
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * Picks a display mode for [contentHz] and asks the window to use it. On panels where
 * [Surface.setFrameRate] only registers an override (RP6 reports
 * supportsFrameRateOverrideByContent=false), preferredDisplayModeId is what actually switches
 * 120 Hz → 60 Hz for a 60 Hz game. Cleared with [clearPreferredDisplayMode].
 *
 * For a low-latency high-refresh path ([preferHighRefresh], on for PlayStation by default and
 * overridable with `debug.phobos.display.prefer_high_refresh=0|1`), a clean integer multiple of
 * the content rate (e.g. 120 Hz for 60 Hz, k=2) is preferred over downshifting to 60 Hz: the panel
 * keeps a shorter refresh period and the compositor has twice as many latch points, without
 * judder as long as the multiple is exact (50 Hz PAL never picks 120 Hz). If no clean multiple is
 * offered, selection falls back to the closest mode as before.
 */
object DisplayRefresh {
    private const val TAG = "PhobosDisplay"

    /** A display mode as selection needs it (modeId + refresh rate in Hz). */
    data class Mode(val modeId: Int, val refreshRate: Double)

    /** Relative tolerance for an integer multiple (0.5%): accepts real PS1 NTSC-I 59.940052 Hz and
     * NTSC-P 59.826098 Hz on RP6's 120.00001 Hz mode (~0.10% / ~0.29% from 2x), while rejecting
     * 50 Hz PAL (~17% off 120 Hz). */
    private const val MULTIPLE_TOLERANCE = 0.005

    /**
     * Chooses the best supported mode for [contentHz]. Pure selection (used by unit tests):
     * with [preferHighRefresh], prefers the highest clean integer multiple k*contentHz (k >= 2)
     * within [MULTIPLE_TOLERANCE], otherwise the closest mode within 30 Hz as before.
     */
    fun selectMode(modes: List<Mode>, contentHz: Double, preferHighRefresh: Boolean): Mode? {
        if (contentHz < 20.0 || contentHz > 240.0 || modes.isEmpty()) return null
        if (preferHighRefresh) {
            val multiples = modes.mapNotNull { mode ->
                val k = (mode.refreshRate / contentHz).roundToInt()
                if (k < 2) return@mapNotNull null
                val error = abs(mode.refreshRate - k * contentHz)
                if (error > mode.refreshRate * MULTIPLE_TOLERANCE) null else Triple(k, error, mode)
            }
            // Highest clean integer multiple wins; ties (same k) break by closest rate, then
            // higher refresh, then lower mode id so selection is deterministic.
            multiples.minWithOrNull(
                compareByDescending<Triple<Int, Double, Mode>> { it.first }
                    .thenBy { it.second }
                    .thenByDescending { it.third.refreshRate }
                    .thenBy { it.third.modeId },
            )?.let { return it.third }
        }
        val best = modes.minByOrNull { abs(it.refreshRate - contentHz) } ?: return null
        // Don't vote for a mode far from the game (e.g. 75 Hz content on only 60/120).
        if (abs(best.refreshRate - contentHz) > 30.0) return null
        return best
    }

    /**
     * Frame rate to vote on [Surface.setFrameRate] for a chosen [selected] display mode.
     * When [preferHighRefresh] picks a clean integer multiple (e.g. 120 Hz for 60 Hz PS1), voting
     * 60 Hz on the surface triggers Qualcomm's Penguin frame-pacer (`penguinQueueBuffer`) to stall
     * `vkQueuePresentKHR` by ~10-15 ms/frame and adds SurfaceFlinger judder. Returning 0.0 clears
     * the surface override while `preferredDisplayModeId` holds the panel cleanly at 120 Hz.
     * On 60 Hz panels, PAL 50 Hz, or when [preferHighRefresh] is off, returns [contentHz].
     */
    fun surfaceFrameRate(selected: Mode?, contentHz: Double, preferHighRefresh: Boolean): Double {
        if (contentHz <= 0.0) return 0.0
        if (preferHighRefresh && selected != null) {
            val k = (selected.refreshRate / contentHz).roundToInt()
            if (k >= 2) {
                val error = abs(selected.refreshRate - k * contentHz)
                if (error <= selected.refreshRate * MULTIPLE_TOLERANCE) return 0.0
            }
        }
        return contentHz
    }

    fun preferContentRate(activity: Activity, contentHz: Double, preferHighRefresh: Boolean = false): Mode? {
        if (contentHz < 20.0 || contentHz > 240.0) {
            clearPreferredDisplayMode(activity)
            return null
        }
        @Suppress("DEPRECATION")
        val display = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            activity.display
        } else {
            activity.windowManager.defaultDisplay
        } ?: return null
        val modes = display.supportedModes.map { Mode(it.modeId, it.refreshRate.toDouble()) }
        val selected = selectMode(modes, contentHz, preferHighRefresh)
        if (shouldClearPreferredDisplayMode(selected)) {
            // No usable mode for this content rate: clear any prior game's mode so it never sticks.
            clearPreferredDisplayMode(activity)
            return null
        }
        val best = selected ?: return null
        val attrs = activity.window.attributes
        if (attrs.preferredDisplayModeId != best.modeId) {
            attrs.preferredDisplayModeId = best.modeId
            activity.window.attributes = attrs
            Log.i(TAG, "preferredDisplayModeId=${best.modeId} (${best.refreshRate} Hz) for content $contentHz Hz" +
                if (preferHighRefresh) " (high-refresh integer multiple preferred)" else "")
        }
        return best
    }

    /**
     * Whether a [preferContentRate] selection result must call [clearPreferredDisplayMode] so a
     * prior game's preferred display mode never sticks when no mode fits the new content rate.
     * Pure helper for JVM unit tests.
     */
    fun shouldClearPreferredDisplayMode(selected: Mode?): Boolean = selected == null

    /** Active display refresh rate in Hz for the HUD, or null when unavailable. */
    fun currentRefreshRate(activity: Activity): Double? {
        @Suppress("DEPRECATION")
        val display = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            activity.display
        } else {
            activity.windowManager.defaultDisplay
        } ?: return null
        val modeRate = runCatching { display.mode.refreshRate.toDouble() }.getOrNull()
        if (modeRate != null && modeRate > 1.0) return modeRate
        return runCatching { display.refreshRate.toDouble() }.getOrNull()?.takeIf { it > 1.0 }
    }

    fun clearPreferredDisplayMode(activity: Activity) {
        val attrs = activity.window.attributes
        if (attrs.preferredDisplayModeId == 0) return
        attrs.preferredDisplayModeId = 0
        activity.window.attributes = attrs
        Log.i(TAG, "preferredDisplayModeId cleared")
    }

    /** Applies [rateHz] to [surface], or clears any prior frame-rate vote when [rateHz] <= 0. */
    fun applySurfaceFrameRate(surface: Surface, rateHz: Double) {
        if (rateHz > 0.0) setSurfaceFrameRate(surface, rateHz) else clearSurfaceFrameRate(surface)
    }

    /** Matches Mupen's SurfaceView vote: DEFAULT compatibility, seamless-or-always. */
    fun setSurfaceFrameRate(surface: Surface, contentHz: Double) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R || contentHz <= 0.0) return
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            surface.setFrameRate(
                contentHz.toFloat(),
                Surface.FRAME_RATE_COMPATIBILITY_DEFAULT,
                Surface.CHANGE_FRAME_RATE_ALWAYS,
            )
        } else {
            surface.setFrameRate(contentHz.toFloat(), Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
        }
    }

    fun clearSurfaceFrameRate(surface: Surface) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            surface.setFrameRate(0f, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT, Surface.CHANGE_FRAME_RATE_ALWAYS)
        } else {
            surface.setFrameRate(0f, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
        }
    }
}
