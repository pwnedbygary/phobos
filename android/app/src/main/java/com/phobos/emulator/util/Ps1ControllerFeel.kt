package com.phobos.emulator.util

/**
 * The DualShock's controller feel (DuckStation parity): analog sensitivity, analog deadzone, and
 * the left stick acting as the D-pad while the pad is in Digital mode. PlayStation-only settings
 * (EmulationMenu), handed live to the PS1 core so changes apply without restarting the game.
 */
object Ps1ControllerFeel {
    const val MIN_SENSITIVITY = 100
    const val MAX_SENSITIVITY = 150
    /** DuckStation's default 1.33x: a circular stick reaches full 0..255 travel at ~75% deflection. */
    const val DEFAULT_SENSITIVITY = 133
    val sensitivityOptions = listOf(100, 110, 120, 125, 133, 140, 150)

    const val MIN_DEADZONE = 0
    const val MAX_DEADZONE = 30
    /** DuckStation's default: crisp, no software deadzone. */
    const val DEFAULT_DEADZONE = 0
    val deadzoneOptions = listOf(0, 5, 10, 15, 20, 25, 30)

    /** On by default (DuckStation's AnalogDPadInDigitalMode): digital-mode games get D-pad from the stick. */
    const val DEFAULT_ANALOG_IN_DIGITAL = true

    fun sensitivityLabel(percent: Int): String = "${clampSensitivity(percent)}%"
    fun deadzoneLabel(percent: Int): String = "${clampDeadzone(percent)}%"

    fun clampSensitivity(percent: Int): Int = percent.coerceIn(MIN_SENSITIVITY, MAX_SENSITIVITY)
    fun clampDeadzone(percent: Int): Int = percent.coerceIn(MIN_DEADZONE, MAX_DEADZONE)
}
