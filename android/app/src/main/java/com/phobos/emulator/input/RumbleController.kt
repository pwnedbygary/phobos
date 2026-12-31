package com.phobos.emulator.input

import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * Helpers for the packed PS1 DualShock / N64 Rumble Pak motor word and the
 * vibration amplitudes derived from it.
 *
 * The native side packs the two motors into one atomic 32-bit word:
 * strong (large motor) in the high 16 bits and weak (small motor) in the low
 * 16 bits, each 0..65535.
 */
object RumbleMotors {
    const val MAX = 65535

    fun pack(strong: Int, weak: Int): Int =
        ((strong.coerceIn(0, MAX)) shl 16) or weak.coerceIn(0, MAX)

    fun strong(packed: Int): Int = (packed ushr 16) and 0xFFFF

    fun weak(packed: Int): Int = packed and 0xFFFF

    /** One motor's raw 0..65535 intensity as a 0..255 vibration amplitude (0 stays 0). */
    fun amplitude(raw: Int): Int {
        val value = raw.coerceIn(0, MAX)
        if (value == 0) return 0
        return ((value * 255.0) / MAX).roundToInt().coerceIn(1, 255)
    }

    /**
     * Combined amplitude for a single vibration motor: the large (strong) motor
     * weighted ~75% and the small (weak) motor ~25%. Zero when both are off.
     */
    fun combined(strongAmplitude: Int, weakAmplitude: Int): Int {
        val strong = strongAmplitude.coerceIn(0, 255)
        val weak = weakAmplitude.coerceIn(0, 255)
        if (strong == 0 && weak == 0) return 0
        return ((strong * 75.0 + weak * 25.0) / 100.0).roundToInt().coerceIn(1, 255)
    }
}

/**
 * A sustained vibration pattern: [repeat] is 0 so the waveform loops
 * indefinitely until the platform vibrator is cancelled. There is no decaying
 * hit envelope, so sustained game rumble keeps running.
 */
data class RumbleWaveform(val timings: LongArray, val amplitudes: IntArray, val repeat: Int) {
    companion object {
        const val SUSTAIN_SEGMENT_MS = 60_000L

        fun sustained(amplitude: Int): RumbleWaveform {
            val amp = amplitude.coerceIn(1, 255)
            return RumbleWaveform(
                timings = longArrayOf(0L, SUSTAIN_SEGMENT_MS),
                amplitudes = intArrayOf(0, amp),
                repeat = 0,
            )
        }
    }
}

/**
 * Drives a physical rumble output from the polled packed motor state.
 *
 * The vibration stays active continuously while either motor is nonzero and is
 * cancelled immediately when both motors reach 0, on pause, or when disabled.
 * Intensity updates are only restarted when a motor amplitude changes
 * significantly, avoiding binder chatter at the 60 Hz poll rate.
 */
class RumbleController(
    private val output: RumbleOutput,
    private val updateThreshold: Int = 12,
) {
    interface RumbleOutput {
        /** Start (or replace) sustained vibration with motor amplitudes in 0..255. */
        fun start(strongAmplitude: Int, weakAmplitude: Int)

        /** Stop both motors immediately. */
        fun cancel()
    }

    var isActive: Boolean = false
        private set
    private var appliedStrong = 0
    private var appliedWeak = 0

    /** Updates from the packed 32-bit motor word (strong high 16, weak low 16). */
    fun update(packed: Int, enabled: Boolean = true) {
        updateMotors(RumbleMotors.strong(packed), RumbleMotors.weak(packed), enabled)
    }

    fun updateMotors(strongRaw: Int, weakRaw: Int, enabled: Boolean = true) {
        if (!enabled) {
            stop()
            return
        }
        val strong = RumbleMotors.amplitude(strongRaw)
        val weak = RumbleMotors.amplitude(weakRaw)
        if (strong == 0 && weak == 0) {
            stop()
            return
        }
        if (!isActive ||
            abs(strong - appliedStrong) >= updateThreshold ||
            abs(weak - appliedWeak) >= updateThreshold
        ) {
            output.start(strong, weak)
            isActive = true
            appliedStrong = strong
            appliedWeak = weak
        }
    }

    /** Cancels any active vibration immediately; safe to call repeatedly. */
    fun stop() {
        if (!isActive) return
        isActive = false
        appliedStrong = 0
        appliedWeak = 0
        output.cancel()
    }
}
