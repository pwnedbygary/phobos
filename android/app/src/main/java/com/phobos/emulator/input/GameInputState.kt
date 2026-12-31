package com.phobos.emulator.input

import android.view.InputDevice
import android.view.MotionEvent
import com.phobos.emulator.PhobosCore
import com.phobos.emulator.launch.LaunchSystems
import kotlin.math.abs

/**
 * Single shared source of truth for the current virtual controller state.
 *
 * Every input path writes into this object — the Activity-level joystick fallback
 * (MainActivity), the emulator screen's key handler, its SurfaceView motion listener and the
 * on-screen touch controls — and the combined state is pushed to the native core in one JNI
 * call. This prevents one path (e.g. stick motion) from pushing a button mask of zero and
 * clearing buttons held through another path (e.g. hardware keys), which used to show up as
 * dropped or "rapid fire" inputs whenever a stick moved while a button was held.
 *
 * All members are used from the main thread.
 */
object GameInputState {
    var lx = 0f
    var ly = 0f
    var rx = 0f
    var ry = 0f
    var hwButtons = 0
    var virtualButtons = 0
    /** What the right stick presses in a PSP game ([PspRightStick]): apart from [hwButtons], so each lets go alone. */
    var rightStickButtons = 0
        private set
    /** The right stick's latched directions ([stickDirections]). */
    private var rightStickDirections = 0

    // Hotkey support: many controllers report the D-pad as HAT axes and the triggers and sticks as
    // axes (motion events), not keys, so key events alone never show them to the hotkeys. This set
    // holds the hotkey tokens held that way: the hat's D-pad keycodes, a trigger's L2/R2 keycode and
    // each stick direction's axis token (HotkeyTokens), so combos like Back + D-pad Right can match.
    val hotkeyKeys = mutableSetOf<Int>()
    var hotkeyKeysVersion = 0
        private set

    /** Hotkey tokens whose game input is held back: their key is a combo modifier or action. */
    var consumedHotkeyKeys = emptySet<Int>()

    /** Re-evaluates hotkey combos when the hat changes (a motion event doesn't re-run the check). */
    var onHotkeyKeysChanged: (() -> Unit)? = null

    /** Called when a physical controller produces input; the touch overlay hides itself. */
    var onPhysicalInput: (() -> Unit)? = null

    private const val HAT_PRESS_THRESHOLD = 0.5f

    // Hysteresis for axis-mapped digital buttons (triggers, hats, stick-as-buttons). The press
    // threshold matches ares' digital qualifier (±16384 / 32767 ≈ 50% deflection); a button only
    // releases below RELEASE_THRESHOLD so a noisy axis near the boundary can't chatter (the PS1
    // "rapid fire" symptom). ares has no release hysteresis — a deliberate deviation for Android's
    // noisier controller axes.
    private const val PRESS_THRESHOLD = 0.5f
    private const val RELEASE_THRESHOLD = 0.4f

    // Analog trigger fallback (L2/R2 reported only as axes): a crisp threshold
    // for handheld Hall-effect trigger pulls, with hysteresis so the edge
    // cannot chatter around the boundary.
    private const val TRIGGER_PRESS_THRESHOLD = 0.35f
    private const val TRIGGER_RELEASE_THRESHOLD = 0.25f

    /** Stick deflection that counts as "the player is using a physical controller". */
    private const val PHYSICAL_ACTIVITY_THRESHOLD = 0.35f

    private const val FIRST_STICK_BIT = PhobosCore.Input.LS_UP
    private const val LAST_STICK_BIT = PhobosCore.Input.RS_RIGHT

    /** Last latched press state per core bit driven by an axis binding, as a bitmask (no per-event boxing). */
    private var axisDigitalState = 0

    /** Bits currently held by the analog L2/R2 fallback (when no explicit axis binding exists). */
    private var triggerFallbackBits = 0

    /** Bits currently held by physical key events ([setButton]); used to OR safely with axis fallbacks. */
    private var keyButtons = 0

    val buttons: Int get() = hwButtons or virtualButtons or rightStickButtons

    /** Reset all state (used when leaving the emulator / starting a new session). */
    fun reset() {
        InputLog.note { "reset, buttons 0x${Integer.toHexString(buttons)}" }
        val hadActiveInput = sentValid &&
            (sentLx != 0f || sentLy != 0f || sentRx != 0f || sentRy != 0f || sentButtons != 0)
        lx = 0f; ly = 0f; rx = 0f; ry = 0f
        hwButtons = 0
        virtualButtons = 0
        rightStickButtons = 0
        rightStickDirections = 0
        axisDigitalState = 0
        triggerFallbackBits = 0
        keyButtons = 0
        hotkeyKeys.clear()
        hotkeyAxisHeldCount = 0
        consumedHotkeyKeys = emptySet()
        lastHatBits = 0
        lastHatKeyBits = 0
        dialogHatKeys = emptySet()
        pushedButtons = 0
        sentValid = false
        EventAxes.clearCache()
        // Never leave the core holding a stale button/stick after a reset: release it explicitly.
        if (hadActiveInput) {
            InputLog.letGoOfAll(sentButtons)
            coreInput.send(0f, 0f, 0f, 0f, 0, 0L)
        }
    }

    /**
     * Release every held button without touching stick state. Called when the emulator loses
     * focus (dialog, pause menu): Android can drop the matching KeyUp for a held button, which
     * would otherwise leave the bit latched forever.
     */
    fun releaseAllButtons() {
        lastHatBits = 0
        lastHatKeyBits = 0
        dialogHatKeys = emptySet()
        hotkeyKeys.clear()
        hotkeyAxisHeldCount = 0
        consumedHotkeyKeys = emptySet()
        rightStickDirections = 0
        // Always clear the axis latch outside the hadInput branch: a separate key release can
        // clear hwButtons while an axis-latched bit is still stale, and it must never survive.
        axisDigitalState = 0
        triggerFallbackBits = 0
        keyButtons = 0
        val released = buttons
        val hadInput = hwButtons != 0 || virtualButtons != 0 || rightStickButtons != 0 ||
            lx != 0f || ly != 0f || rx != 0f || ry != 0f
        if (hadInput) {
            if (released != 0) InputLog.letGoOfAll(released)
            hwButtons = 0
            virtualButtons = 0
            rightStickButtons = 0
            lx = 0f; ly = 0f; rx = 0f; ry = 0f
            push()
        }
    }

    /** Set or clear hardware-mapped digital buttons and push the combined state. */
    fun setButton(bits: Int, down: Boolean, eventTimeMs: Long = 0L) {
        if (down) {
            keyButtons = keyButtons or bits
            hwButtons = hwButtons or bits
        } else {
            keyButtons = keyButtons and bits.inv()
            // Keep a bit still held by the analog trigger fallback (e.g. a dual-reporting
            // controller releasing its key while the trigger axis stays pulled).
            hwButtons = (hwButtons and bits.inv()) or (triggerFallbackBits and bits)
        }
        if (down) onPhysicalInput?.invoke()
        if (eventTimeMs == 0L) {
            push()
            return
        }
        val previousEventTime = activeEventTimeMs
        activeEventTimeMs = eventTimeMs
        try {
            push()
        } finally {
            activeEventTimeMs = previousEventTime
        }
    }

    /** Replace the on-screen (touch) button mask and push. */
    fun updateVirtualButtons(mask: Int) {
        if (mask == virtualButtons) return
        virtualButtons = mask
        push()
    }

    /** Set a stick from the touch overlay (screen-down positive, like the physical axes). */
    fun setTouchStick(left: Boolean, x: Float, y: Float) {
        if (left) { lx = x; ly = y } else { rx = x; ry = y }
        push()
    }

    /**
     * Processes a joystick MotionEvent using the user's input mappings: resolves each stick axis
     * through its binding (falling back to the platform default axis), latches axis-mapped
     * digital buttons with hysteresis and pushes the combined state. [pspRightStick] is Settings'
     * PSP Right Stick, for a PSP game.
     *
     * @return true if the event was a joystick move and was consumed.
     */
    fun handleMotionEvent(event: MotionEvent, mappings: Map<Int, String>, systemName: String, pspRightStick: PspRightStick): Boolean {
        if ((event.source and InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK) return false
        if (event.action != MotionEvent.ACTION_MOVE) return false
        val eventTimeMs = if (InputLatencyLog.enabled) event.eventTime else 0L
        val outer = EventAxes.event
        EventAxes.event = event
        try {
            onJoystickMove(EventAxes, mappings, systemName, pspRightStick, eventTimeMs)
        } finally {
            EventAxes.event = outer
        }
        return true
    }

    /** A joystick's axes by number (MotionEvent.AXIS_*). */
    internal fun interface AxisValues {
        fun value(axis: Int): Float
        /** Whether the device exposes [axis]; true when unknown (JVM tests and generic events). */
        fun hasAxis(axis: Int): Boolean = true
    }

    /** The motion event being handled, as [AxisValues]: one reader for every move. */
    private object EventAxes : AxisValues {
        var event: MotionEvent? = null
        private var cachedDeviceId = -1
        private var hasZ = true
        private var hasRZ = true
        private var hasRX = true
        private var hasRY = true

        fun clearCache() {
            cachedDeviceId = -1
            hasZ = true; hasRZ = true; hasRX = true; hasRY = true
        }

        override fun value(axis: Int) = event!!.getAxisValue(axis)

        override fun hasAxis(axis: Int): Boolean {
            if (axis != MotionEvent.AXIS_Z && axis != MotionEvent.AXIS_RZ &&
                axis != MotionEvent.AXIS_RX && axis != MotionEvent.AXIS_RY
            ) return true
            val e = event ?: return true
            if (e.deviceId != cachedDeviceId) {
                cachedDeviceId = e.deviceId
                val device = e.device
                if (device == null) {
                    hasZ = true; hasRZ = true; hasRX = true; hasRY = true
                } else {
                    hasZ = device.getMotionRange(MotionEvent.AXIS_Z) != null
                    hasRZ = device.getMotionRange(MotionEvent.AXIS_RZ) != null
                    hasRX = device.getMotionRange(MotionEvent.AXIS_RX) != null
                    hasRY = device.getMotionRange(MotionEvent.AXIS_RY) != null
                }
            }
            return when (axis) {
                MotionEvent.AXIS_Z -> hasZ
                MotionEvent.AXIS_RZ -> hasRZ
                MotionEvent.AXIS_RX -> hasRX
                MotionEvent.AXIS_RY -> hasRY
                else -> true
            }
        }
    }

    /** A joystick move, its axes read through [axisValue]: what [handleMotionEvent] does with one. */
    internal fun onJoystickMove(
        axisValue: AxisValues,
        mappings: Map<Int, String>,
        systemName: String,
        pspRightStick: PspRightStick,
        eventTimeMs: Long = 0L,
    ) {
        if (eventTimeMs == 0L) {
            onJoystickMoveInternal(axisValue, mappings, systemName, pspRightStick)
            return
        }
        val previousEventTime = activeEventTimeMs
        activeEventTimeMs = eventTimeMs
        try {
            onJoystickMoveInternal(axisValue, mappings, systemName, pspRightStick)
        } finally {
            activeEventTimeMs = previousEventTime
        }
    }

    private fun onJoystickMoveInternal(
        axisValue: AxisValues,
        mappings: Map<Int, String>,
        systemName: String,
        pspRightStick: PspRightStick,
    ) {
        val bindings = InputBindings.of(mappings)
        val hatActive = updateHatDpad(axisValue)
        updateHotkeyAxes(axisValue)

        val newLx = stickAxis(axisValue, bindings, PhobosCore.Input.LS_LEFT, PhobosCore.Input.LS_RIGHT, MotionEvent.AXIS_X)
        val newLy = stickAxis(axisValue, bindings, PhobosCore.Input.LS_UP, PhobosCore.Input.LS_DOWN, MotionEvent.AXIS_Y)
        val newRx = stickAxis(axisValue, bindings, PhobosCore.Input.RS_LEFT, PhobosCore.Input.RS_RIGHT, MotionEvent.AXIS_Z)
        val newRy = stickAxis(axisValue, bindings, PhobosCore.Input.RS_UP, PhobosCore.Input.RS_DOWN, MotionEvent.AXIS_RZ)

        // Only the N64 latches stick-as-button bits (17-24): its right stick drives the
        // C-buttons. Every other system leaves stick bits alone: the right stick is analog there
        // (e.g. the PS1 DualShock camera), or what the PSP's Right Stick makes it (updateSticks).
        val latchStickBits = systemName.contains("Nintendo 64", ignoreCase = true)

        var axisButtonPressed = false
        val axisBindings = bindings.axisBindings
        for (index in 0 until axisBindings.size) {
            val binding = axisBindings[index]
            val hotkeyToken = axisHotkeyToken(binding)
            if (hotkeyToken != null && consumedHotkeyKeys.isNotEmpty() && hotkeyToken in consumedHotkeyKeys) continue
            val isStickBit = binding.bit >= FIRST_STICK_BIT && binding.bit <= LAST_STICK_BIT
            if (isStickBit && !latchStickBits) continue
            val value = axisValue.value(resolveStickAxis(binding.axis, axisValue))
            val magnitude = if (binding.positive) value else -value
            val wasPressed = (axisDigitalState and binding.bit) != 0
            val pressed = axisPressed(magnitude, wasPressed)
            axisDigitalState = if (pressed) axisDigitalState or binding.bit else axisDigitalState and binding.bit.inv()
            hwButtons = if (pressed) hwButtons or binding.bit else hwButtons and binding.bit.inv()
            if (pressed && !wasPressed) axisButtonPressed = true
        }

        // L2/R2 axis fallback: controllers that report triggers only as analog axes
        // (and without an explicit axis binding for that button) still work out of
        // the box, OR'd safely with physical L2/R2 key events.
        if (updateTriggerFallback(axisValue, bindings)) axisButtonPressed = true

        updateSticks(newLx, newLy, newRx, newRy, systemName, pspRightStick)
        push()

        val stickActive = maxOf(
            maxOf(abs(newLx), abs(newLy)),
            maxOf(abs(newRx), abs(newRy)),
        ) > PHYSICAL_ACTIVITY_THRESHOLD
        if (hatActive || axisButtonPressed || stickActive) onPhysicalInput?.invoke()
    }

    /**
     * Takes the sticks' positions, as the user's bindings give them, for a game of [systemName]; the
     * caller pushes. A PSP game has one analog stick, so [pspRightStick] can make the right stick
     * press buttons, or be that stick. The right stick still goes to the core as itself in every
     * choice: the PSP core hands it to games patched to read a second stick (ares/psp/kernel/ctrl.cpp).
     */
    internal fun updateSticks(newLx: Float, newLy: Float, newRx: Float, newRy: Float, systemName: String, pspRightStick: PspRightStick) {
        val rightStick = if (systemName == LaunchSystems.PSP) pspRightStick else PspRightStick.OFF
        rightStickDirections = stickDirections(newRx, newRy, rightStickDirections)
        rightStickButtons = rightStick.buttons(rightStickDirections)
        if (rightStick == PspRightStick.ANALOG) {
            lx = newRx; ly = newRy
        } else {
            lx = newLx; ly = newLy
        }
        rx = newRx; ry = newRy
    }

    /** Whether a button an axis drives is down at [magnitude], its direction's deflection, with the hysteresis above. */
    internal fun axisPressed(magnitude: Float, wasPressed: Boolean): Boolean =
        magnitude > if (wasPressed) RELEASE_THRESHOLD else PRESS_THRESHOLD

    /** Analog trigger fallback hysteresis: crisp 0.35 press, 0.25 release. */
    private fun triggerPressed(magnitude: Float, wasPressed: Boolean): Boolean =
        magnitude > if (wasPressed) TRIGGER_RELEASE_THRESHOLD else TRIGGER_PRESS_THRESHOLD

    /**
     * Applies the automatic L2/R2 analog-trigger fallback for triggers not explicitly bound to an axis.
     * Returns true when a trigger bit newly pressed (physical-activity notification).
     */
    private fun updateTriggerFallback(axisValue: AxisValues, bindings: InputBindings): Boolean {
        var newlyPressed = false
        val l2Consumed = consumedHotkeyKeys.isNotEmpty() &&
            android.view.KeyEvent.KEYCODE_BUTTON_L2 in consumedHotkeyKeys
        if (!l2Consumed && bindings.axisFor(PhobosCore.Input.L2) == null) {
            val magnitude = maxOf(axisValue.value(MotionEvent.AXIS_LTRIGGER), axisValue.value(MotionEvent.AXIS_BRAKE))
            val was = (triggerFallbackBits and PhobosCore.Input.L2) != 0
            if (triggerPressed(magnitude, was)) {
                if (!was) {
                    triggerFallbackBits = triggerFallbackBits or PhobosCore.Input.L2
                    newlyPressed = true
                }
                hwButtons = hwButtons or PhobosCore.Input.L2
            } else {
                clearTriggerFallbackBit(PhobosCore.Input.L2)
            }
        } else {
            clearTriggerFallbackBit(PhobosCore.Input.L2)
        }
        val r2Consumed = consumedHotkeyKeys.isNotEmpty() &&
            android.view.KeyEvent.KEYCODE_BUTTON_R2 in consumedHotkeyKeys
        if (!r2Consumed && bindings.axisFor(PhobosCore.Input.R2) == null) {
            val magnitude = maxOf(axisValue.value(MotionEvent.AXIS_RTRIGGER), axisValue.value(MotionEvent.AXIS_GAS))
            val was = (triggerFallbackBits and PhobosCore.Input.R2) != 0
            if (triggerPressed(magnitude, was)) {
                if (!was) {
                    triggerFallbackBits = triggerFallbackBits or PhobosCore.Input.R2
                    newlyPressed = true
                }
                hwButtons = hwButtons or PhobosCore.Input.R2
            } else {
                clearTriggerFallbackBit(PhobosCore.Input.R2)
            }
        } else {
            clearTriggerFallbackBit(PhobosCore.Input.R2)
        }
        return newlyPressed
    }

    private fun clearTriggerFallbackBit(bit: Int) {
        if ((triggerFallbackBits and bit) == 0) return
        triggerFallbackBits = triggerFallbackBits and bit.inv()
        if ((keyButtons and bit) == 0) hwButtons = hwButtons and bit.inv()
    }

    /**
     * The directions (D-pad bits) a stick at [x], [y] holds, each latched from those it [held] as
     * [axisPressed] latches a button: a diagonal holds two, and a stick resting near the edge doesn't chatter.
     */
    internal fun stickDirections(x: Float, y: Float, held: Int): Int {
        fun latch(direction: Int, magnitude: Float) = if (axisPressed(magnitude, (held and direction) != 0)) direction else 0
        return latch(PhobosCore.Input.UP, -y) or latch(PhobosCore.Input.DOWN, y) or
            latch(PhobosCore.Input.LEFT, -x) or latch(PhobosCore.Input.RIGHT, x)
    }

    /** Push the combined sticks + buttons to the native core, skipping identical states. */
    fun push() {
        val now = buttons
        if (now != pushedButtons) {
            InputLog.buttons(pushedButtons, now)
            pushedButtons = now
        }
        if (sentValid && now == sentButtons && lx == sentLx && ly == sentLy && rx == sentRx && ry == sentRy) return
        sentLx = lx; sentLy = ly; sentRx = rx; sentRy = ry; sentButtons = now
        sentValid = true
        val eventTimeMs = if (InputLatencyLog.enabled) activeEventTimeMs else 0L
        coreInput.send(lx, ly, rx, ry, now, eventTimeMs)
    }

    /** Android eventTime (uptime ms) of the event being dispatched; 0 outside an event or when logging is off. */
    internal var activeEventTimeMs: Long = 0L

    /** The buttons [push] last sent. */
    private var pushedButtons = 0

    // Last state handed to the native core, so identical motion samples don't cross JNI or churn atomics.
    // Invalidated by reset() (which releases any active input first).
    private var sentLx = 0f
    private var sentLy = 0f
    private var sentRx = 0f
    private var sentRy = 0f
    private var sentButtons = 0
    private var sentValid = false

    /** What [push] sends the sticks and buttons to. */
    internal fun interface CoreInput {
        fun send(lx: Float, ly: Float, rx: Float, ry: Float, buttons: Int, eventTimeMs: Long)
    }

    /** Where [push] sends the state: the native core (JVM tests, without the native library, replace it). */
    internal var coreInput = CoreInput { lx, ly, rx, ry, buttons, eventTimeMs ->
        if (eventTimeMs != 0L) PhobosCore.setInputWithEventTime(lx, ly, rx, ry, buttons, eventTimeMs)
        else PhobosCore.setInput(lx, ly, rx, ry, buttons)
    }

    /**
     * Latches the D-pad hat (AXIS_HAT_X/Y) into the gameplay D-pad bits and the hotkey key set.
     * Many controllers report the D-pad ONLY as a hat, so it must drive the core's D-pad bits
     * (0..3) for every system, not just hotkey combos.
     *
     * @return true when any hat direction is pressed.
     */
    private fun updateHatDpad(axisValue: AxisValues): Boolean {
        val hatX = axisValue.value(MotionEvent.AXIS_HAT_X)
        val hatY = axisValue.value(MotionEvent.AXIS_HAT_Y)
        val left = hatX < -HAT_PRESS_THRESHOLD
        val right = hatX > HAT_PRESS_THRESHOLD
        val up = hatY < -HAT_PRESS_THRESHOLD
        val down = hatY > HAT_PRESS_THRESHOLD

        fun setKey(keyCode: Int, pressed: Boolean) {
            if (pressed) {
                if (keyCode !in hotkeyKeys) hotkeyKeys.add(keyCode)
            } else if (keyCode in hotkeyKeys) hotkeyKeys.remove(keyCode)
        }
        setKey(android.view.KeyEvent.KEYCODE_DPAD_LEFT, left)
        setKey(android.view.KeyEvent.KEYCODE_DPAD_RIGHT, right)
        setKey(android.view.KeyEvent.KEYCODE_DPAD_UP, up)
        setKey(android.view.KeyEvent.KEYCODE_DPAD_DOWN, down)

        val dpadBits = (if (up) PhobosCore.Input.UP else 0) or
            (if (down) PhobosCore.Input.DOWN else 0) or
            (if (left) PhobosCore.Input.LEFT else 0) or
            (if (right) PhobosCore.Input.RIGHT else 0)
        // Only act when the hat changed: re-running hotkey matching on every stick motion event
        // would fire a held combo again, and rewriting all four D-pad bits would release a D-pad
        // that the controller reports as keys. Only the bits the hat itself set are cleared.
        if (dpadBits != lastHatKeyBits) {
            lastHatKeyBits = dpadBits
            hotkeyKeysVersion++
            onHotkeyKeysChanged?.invoke()
        }
        // After the callback: a hotkey may have taken the D-pad as a combo key.
        val effectiveDpadBits = dpadBits and consumedDpadMask()
        if (effectiveDpadBits != lastHatBits) {
            hwButtons = (hwButtons and lastHatBits.inv()) or effectiveDpadBits
            lastHatBits = effectiveDpadBits
            push()
        }
        return dpadBits != 0
    }

    private var lastHatBits = 0
    private var lastHatKeyBits = 0
    // Primitive reusable buffers so the per-motion-event hotkey-axis check allocates nothing.
    private val hotkeyAxisHeld = IntArray(16)
    private var hotkeyAxisHeldCount = 0
    private val hotkeyAxisScratch = IntArray(16)
    private var hotkeyAxisSource: AxisValues? = null
    private val hotkeyAxisReader: (Int) -> Float = { axis -> hotkeyAxisSource!!.value(axis) }

    /** Re-applies hotkey consumption to the D-pad the hat itself is holding. */
    fun applyHotkeyConsumption() {
        val effective = lastHatKeyBits and consumedDpadMask()
        if (effective != lastHatBits) {
            hwButtons = (hwButtons and lastHatBits.inv()) or effective
            lastHatBits = effective
            push()
        }
    }

    private fun consumedDpadMask(): Int {
        val taken = consumedHotkeyKeys
        return (if (android.view.KeyEvent.KEYCODE_DPAD_UP in taken) 0 else PhobosCore.Input.UP) or
            (if (android.view.KeyEvent.KEYCODE_DPAD_DOWN in taken) 0 else PhobosCore.Input.DOWN) or
            (if (android.view.KeyEvent.KEYCODE_DPAD_LEFT in taken) 0 else PhobosCore.Input.LEFT) or
            (if (android.view.KeyEvent.KEYCODE_DPAD_RIGHT in taken) 0 else PhobosCore.Input.RIGHT)
    }

    /** The hat's directions, as the D-pad's keycodes, that a PSP system dialog's window last reported. */
    private var dialogHatKeys = emptySet<Int>()

    private val dpadKeys = setOf(android.view.KeyEvent.KEYCODE_DPAD_UP, android.view.KeyEvent.KEYCODE_DPAD_DOWN,
        android.view.KeyEvent.KEYCODE_DPAD_LEFT, android.view.KeyEvent.KEYCODE_DPAD_RIGHT)

    /**
     * A joystick's motion in a PSP system dialog, whose window has the controller's motion while it's up: its hat's
     * D-pad there is the hotkeys' alone ([hotkeyKeys]), so a combo with a direction completes, the game getting nothing
     * until the dialog is answered. The event goes on to the window, where Android makes D-pad keys of the unhandled
     * hat that move the dialog's selection; [hatDirectionTaken] says which of those a hotkey has taken.
     */
    fun handleDialogMotionEvent(event: MotionEvent) {
        if ((event.source and InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK) return
        if (event.action != MotionEvent.ACTION_MOVE) return
        onDialogJoystickMove { axis -> event.getAxisValue(axis) }
    }

    /** A dialog's joystick move, its axes read through [axisValue]: what [handleDialogMotionEvent] does. */
    internal fun onDialogJoystickMove(axisValue: AxisValues) {
        val hatX = axisValue.value(MotionEvent.AXIS_HAT_X)
        val hatY = axisValue.value(MotionEvent.AXIS_HAT_Y)
        val keys = buildSet {
            if (hatX < -HAT_PRESS_THRESHOLD) add(android.view.KeyEvent.KEYCODE_DPAD_LEFT)
            if (hatX > HAT_PRESS_THRESHOLD) add(android.view.KeyEvent.KEYCODE_DPAD_RIGHT)
            if (hatY < -HAT_PRESS_THRESHOLD) add(android.view.KeyEvent.KEYCODE_DPAD_UP)
            if (hatY > HAT_PRESS_THRESHOLD) add(android.view.KeyEvent.KEYCODE_DPAD_DOWN)
        }
        if (keys == dialogHatKeys) return
        InputLog.note { "dialog hat $keys" }
        hotkeyKeys.removeAll(dialogHatKeys)
        hotkeyKeys.addAll(keys)
        dialogHatKeys = keys
        hotkeyKeysVersion++
        onHotkeyKeysChanged?.invoke()
    }

    /**
     * The dialog gone: a direction its hat still holds goes on as the game's hat's (updateHatDpad), so letting go of it
     * reaches the hotkeys, and counts as already given to the game, so the game gets it only once it's pressed again,
     * as a key pressed in the dialog.
     */
    fun endDialogMotion() {
        val held = (if (android.view.KeyEvent.KEYCODE_DPAD_UP in dialogHatKeys) PhobosCore.Input.UP else 0) or
            (if (android.view.KeyEvent.KEYCODE_DPAD_DOWN in dialogHatKeys) PhobosCore.Input.DOWN else 0) or
            (if (android.view.KeyEvent.KEYCODE_DPAD_LEFT in dialogHatKeys) PhobosCore.Input.LEFT else 0) or
            (if (android.view.KeyEvent.KEYCODE_DPAD_RIGHT in dialogHatKeys) PhobosCore.Input.RIGHT else 0)
        lastHatKeyBits = held
        lastHatBits = held
        dialogHatKeys = emptySet()
    }

    /**
     * Whether a hotkey has taken [keyCode], a D-pad direction: then the key Android makes of a dialog's hat for it
     * doesn't move the dialog's selection.
     */
    fun hatDirectionTaken(keyCode: Int): Boolean = keyCode in dpadKeys && keyCode in consumedHotkeyKeys

    /**
     * The trigger axes and the stick directions: their held tokens join [hotkeyKeys], so a combo can
     * use a trigger reported only as an axis, or a stick direction.
     */
    private fun updateHotkeyAxes(axisValue: AxisValues) {
        val previousSource = hotkeyAxisSource
        hotkeyAxisSource = axisValue
        val count = try {
            CapturePolicy.fillHotkeyAxisTokens(hotkeyAxisReader, hotkeyAxisHeld, hotkeyAxisHeldCount, hotkeyAxisScratch)
        } finally {
            hotkeyAxisSource = previousSource
        }
        val tokens = hotkeyAxisScratch
        var unchanged = count == hotkeyAxisHeldCount
        if (unchanged) {
            for (i in 0 until count) {
                val token = tokens[i]
                var found = false
                for (j in 0 until hotkeyAxisHeldCount) if (hotkeyAxisHeld[j] == token) { found = true; break }
                if (!found) { unchanged = false; break }
            }
        }
        if (unchanged) return
        for (i in 0 until hotkeyAxisHeldCount) {
            val token = hotkeyAxisHeld[i]
            var keep = false
            for (j in 0 until count) if (tokens[j] == token) { keep = true; break }
            if (!keep) hotkeyKeys.remove(token)
        }
        for (i in 0 until count) {
            val token = tokens[i]
            var existed = false
            for (j in 0 until hotkeyAxisHeldCount) if (hotkeyAxisHeld[j] == token) { existed = true; break }
            if (!existed) hotkeyKeys.add(token)
        }
        for (i in 0 until count) hotkeyAxisHeld[i] = tokens[i]
        hotkeyAxisHeldCount = count
        hotkeyKeysVersion++
        onHotkeyKeysChanged?.invoke()
    }

    /** The hotkey token an axis binding's game input is suppressed by, if it is a hotkey key. */
    private fun axisHotkeyToken(binding: InputBindings.AxisBinding): Int? = when (binding.axis) {
        MotionEvent.AXIS_HAT_X, MotionEvent.AXIS_HAT_Y -> null
        MotionEvent.AXIS_LTRIGGER, MotionEvent.AXIS_BRAKE -> android.view.KeyEvent.KEYCODE_BUTTON_L2
        MotionEvent.AXIS_RTRIGGER, MotionEvent.AXIS_GAS -> android.view.KeyEvent.KEYCODE_BUTTON_R2
        else -> HotkeyTokens.axis(binding.axis, binding.positive)
    }

    /**
     * Value of one stick axis from its half-axis bindings ([negBit] and [posBit]), falling back
     * to the platform default axis when neither half is bound to an axis.
     *
     * Raw pass-through, ares-style: no frontend dead zone. ares feeds raw ±32767 values to the
     * core, which applies its own authoritative dead zone and response curve; pre-dead-zoning
     * here would stack with the core's and make sticks feel unresponsive.
     */
    private fun stickAxis(axisValue: AxisValues, bindings: InputBindings, negBit: Int, posBit: Int, defaultAxis: Int): Float {
        var negValue = 0f
        var posValue = 0f
        bindings.axisFor(negBit)?.let { b ->
            val v = axisValue.value(resolveStickAxis(b.axis, axisValue))
            if (!b.positive && v < 0f) negValue = v
            else if (b.positive && v > 0f) negValue = -v
        }
        bindings.axisFor(posBit)?.let { b ->
            val v = axisValue.value(resolveStickAxis(b.axis, axisValue))
            if (b.positive && v > 0f) posValue = v
            else if (!b.positive && v < 0f) posValue = -v
        }
        if (negValue != 0f || posValue != 0f) return (negValue + posValue).coerceIn(-1f, 1f)
        return axisValue.value(resolveStickAxis(defaultAxis, axisValue)).coerceIn(-1f, 1f)
    }

    /**
     * Right-stick fallback: pads that expose the right stick on RX/RY instead of Z/RZ
     * (Xbox/Switch/8BitDo layouts) still work with the default Z/RZ bindings when
     * the device has no Z or RZ motion range.
     */
    private fun resolveStickAxis(axis: Int, axisValue: AxisValues): Int {
        if (axis == MotionEvent.AXIS_Z && !axisValue.hasAxis(axis) && axisValue.hasAxis(MotionEvent.AXIS_RX)) {
            return MotionEvent.AXIS_RX
        }
        if (axis == MotionEvent.AXIS_RZ && !axisValue.hasAxis(axis) && axisValue.hasAxis(MotionEvent.AXIS_RY)) {
            return MotionEvent.AXIS_RY
        }
        return axis
    }
}
