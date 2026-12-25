package com.phobos.emulator.input

import android.content.Context
import android.hardware.input.InputManager
import android.os.Build
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import android.view.InputDevice

private fun sustainedEffect(amplitude: Int): VibrationEffect {
    val waveform = RumbleWaveform.sustained(amplitude)
    return VibrationEffect.createWaveform(waveform.timings, waveform.amplitudes, waveform.repeat)
}

/** Single-motor output (device/handheld vibrator or a one-motor gamepad). */
class VibratorRumbleOutput(private val vibrator: Vibrator?) : RumbleController.RumbleOutput {
    override fun start(strongAmplitude: Int, weakAmplitude: Int) {
        val v = vibrator ?: return
        if (!v.hasVibrator()) return
        val amplitude = RumbleMotors.combined(strongAmplitude, weakAmplitude)
        if (amplitude <= 0) return
        try {
            v.vibrate(sustainedEffect(amplitude))
        } catch (_: Exception) {}
    }

    override fun cancel() {
        try {
            vibrator?.cancel()
        } catch (_: Exception) {}
    }
}

/** Dual-motor gamepad output: strong/large motor on the first, weak/small on the second. */
class DualVibratorRumbleOutput(
    private val strongVibrator: Vibrator,
    private val weakVibrator: Vibrator,
) : RumbleController.RumbleOutput {
    private var lastStrong = -1
    private var lastWeak = -1

    override fun start(strongAmplitude: Int, weakAmplitude: Int) {
        if (strongAmplitude != lastStrong) {
            drive(strongVibrator, strongAmplitude)
            lastStrong = strongAmplitude
        }
        if (weakAmplitude != lastWeak) {
            drive(weakVibrator, weakAmplitude)
            lastWeak = weakAmplitude
        }
    }

    override fun cancel() {
        try {
            strongVibrator.cancel()
        } catch (_: Exception) {}
        try {
            weakVibrator.cancel()
        } catch (_: Exception) {}
        lastStrong = -1
        lastWeak = -1
    }

    private fun drive(vibrator: Vibrator, amplitude: Int) {
        try {
            if (amplitude > 0 && vibrator.hasVibrator()) {
                vibrator.vibrate(sustainedEffect(amplitude))
            } else {
                vibrator.cancel()
            }
        } catch (_: Exception) {}
    }
}

/**
 * Fast polling adapter for the packed native motor state.
 *
 * API 31+: routes to a connected gamepad's VibratorManager motors when it
 * reports any (dual motors drive strong/weak individually, one motor gets the
 * combined amplitude); otherwise falls back to the handheld/device vibrator.
 * The target is re-resolved at a modest cadence so hotplug is handled without
 * querying InputManager on every poll.
 */
class AndroidRumbleController(context: Context) {
    private val appContext = context.applicationContext
    private val inputManager: InputManager? = appContext.getSystemService(InputManager::class.java)
    private val defaultVibrator: Vibrator? = resolveDefaultVibrator()
    private val switchable = SwitchableOutput()
    private val controller = RumbleController(switchable)
    private var refreshCountdown = 0
    private var currentKey = UNRESOLVED_KEY

    fun update(packed: Int, enabled: Boolean) {
        if (!enabled) {
            // Pick up hotplugged pads immediately when emulation resumes.
            refreshCountdown = 0
            controller.update(packed, false)
            return
        }
        if (refreshCountdown <= 0) {
            refreshTarget()
            refreshCountdown = TARGET_REFRESH_TICKS
        } else {
            refreshCountdown--
        }
        controller.update(packed, true)
    }

    fun stop() {
        controller.stop()
    }

    private fun resolveDefaultVibrator(): Vibrator? {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            val manager = appContext.getSystemService(VibratorManager::class.java)
            manager?.defaultVibrator?.let { return it }
        }
        return appContext.getSystemService(Vibrator::class.java)
    }

    private fun refreshTarget() {
        var key = DEFAULT_KEY
        var device: InputDevice? = null
        var manager: VibratorManager? = null
        var motorIds: IntArray? = null
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                val ids = inputManager?.inputDeviceIds
                if (ids != null) {
                    for (id in ids) {
                        val candidate = inputManager.getInputDevice(id) ?: continue
                        if (!isGamepad(candidate)) continue
                        val candidateManager = candidate.vibratorManager ?: continue
                        val candidateIds = candidateManager.vibratorIds
                        if (candidateIds.isEmpty()) continue
                        key = ((id.toLong() and 0xFFFF) shl 32) or
                            ((candidateIds.size.toLong() and 0xFF) shl 24) or
                            ((candidateIds[0].toLong() and 0xFF) shl 8) or
                            (if (candidateIds.size > 1) candidateIds[1].toLong() and 0xFF else 0L)
                        device = candidate
                        manager = candidateManager
                        motorIds = candidateIds
                        break
                    }
                }
            }
        } catch (_: Exception) {
            key = DEFAULT_KEY
            device = null
            manager = null
            motorIds = null
        }
        if (key == currentKey) return
        controller.stop()
        val output = try {
            if (device != null && manager != null && motorIds != null) {
                if (motorIds.size >= 2) {
                    DualVibratorRumbleOutput(
                        manager.getVibrator(motorIds[0]),
                        manager.getVibrator(motorIds[1]),
                    )
                } else {
                    VibratorRumbleOutput(manager.getVibrator(motorIds[0]))
                }
            } else {
                VibratorRumbleOutput(defaultVibrator)
            }
        } catch (_: Exception) {
            VibratorRumbleOutput(defaultVibrator)
        }
        switchable.target = output
        currentKey = key
    }

    private fun isGamepad(device: InputDevice): Boolean =
        device.supportsSource(InputDevice.SOURCE_GAMEPAD) || device.supportsSource(InputDevice.SOURCE_JOYSTICK)

    private class SwitchableOutput : RumbleController.RumbleOutput {
        var target: RumbleController.RumbleOutput? = null

        override fun start(strongAmplitude: Int, weakAmplitude: Int) {
            target?.start(strongAmplitude, weakAmplitude)
        }

        override fun cancel() {
            target?.cancel()
        }
    }

    private companion object {
        const val TARGET_REFRESH_TICKS = 30 // ~0.5 s at the 16 ms poll cadence
        const val DEFAULT_KEY = 0L
        const val UNRESOLVED_KEY = Long.MIN_VALUE
    }
}
