package com.phobos.emulator.input

import com.phobos.emulator.PhobosCore.Input
import com.phobos.emulator.launch.LaunchSystems
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

/**
 * GameInputState push dedupe and edge preservation: identical states stay off JNI, every button /
 * axis change and reset/focus release reaches the core, and one joystick event lands all its
 * changes together.
 */
class GameInputStateTest {
    private data class Push(val lx: Float, val ly: Float, val rx: Float, val ry: Float, val buttons: Int)

    private val pushes = mutableListOf<Push>()
    private lateinit var savedCoreInput: GameInputState.CoreInput

    @Before
    fun start() {
        GameInputState.reset()
        savedCoreInput = GameInputState.coreInput
        GameInputState.coreInput = GameInputState.CoreInput { lx, ly, rx, ry, buttons, _ ->
            pushes += Push(lx, ly, rx, ry, buttons)
        }
        pushes.clear()
    }

    @After
    fun stop() {
        GameInputState.onHotkeyKeysChanged = null
        GameInputState.reset()
        GameInputState.coreInput = savedCoreInput
    }

    @Test
    fun unchangedStatesAndButtonsDoNotCrossJni() {
        GameInputState.setButton(Input.A, true)
        assertEquals(1, pushes.size)
        assertEquals(Input.A, pushes.last().buttons)

        GameInputState.setButton(Input.A, true)
        GameInputState.push()
        assertEquals("identical states must not be pushed again", 1, pushes.size)

        GameInputState.setTouchStick(left = true, x = 0.5f, y = -0.25f)
        GameInputState.setTouchStick(left = true, x = 0.5f, y = -0.25f)
        assertEquals(2, pushes.size)

        GameInputState.setTouchStick(left = false, x = 0.25f, y = 0f)
        assertEquals(3, pushes.size)
        GameInputState.setTouchStick(left = false, x = 0.25f, y = 0f)
        assertEquals(3, pushes.size)
    }

    @Test
    fun everyButtonEdgeIsDeliveredInOrder() {
        GameInputState.setButton(Input.A, true)
        GameInputState.setButton(Input.B, true)
        GameInputState.setButton(Input.A, false)
        GameInputState.setButton(Input.B, false)
        assertEquals(
            listOf(Input.A, Input.A or Input.B, Input.B, 0),
            pushes.map { it.buttons },
        )
    }

    @Test
    fun aSingleMotionEventLandsAxesAndButtonsTogether() {
        // Two non-hat, non-stick axis bindings plus the left stick move in the same event.
        val mappings = mapOf(
            Input.UP to "a:30:0",
            Input.L2 to "a:31:1",
        )
        val axes = mapOf(0 to 0.5f, 1 to -0.25f, 30 to -1f, 31 to 1f)
        GameInputState.onJoystickMove({ axes[it] ?: 0f }, mappings, LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(1, pushes.size)
        val push = pushes.last()
        assertEquals(0.5f, push.lx, 0f)
        assertEquals(-0.25f, push.ly, 0f)
        assertEquals(Input.UP or Input.L2, push.buttons)

        // An identical move is deduped and keeps the same merged state.
        GameInputState.onJoystickMove({ axes[it] ?: 0f }, mappings, LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(1, pushes.size)

        // Releasing only the stick axes keeps buttons merged and sends the changed axes.
        val stickOnly = mapOf(0 to 0f, 1 to 0f, 30 to -1f, 31 to 1f)
        GameInputState.onJoystickMove({ stickOnly[it] ?: 0f }, mappings, LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(2, pushes.size)
        assertEquals(0f, pushes.last().lx, 0f)
        assertEquals(Input.UP or Input.L2, pushes.last().buttons)
    }

    @Test
    fun resetReleasesActiveStateAndInvalidatesDedupe() {
        GameInputState.setButton(Input.A, true)
        GameInputState.setTouchStick(left = true, x = 0.5f, y = 0f)
        assertEquals(2, pushes.size)
        pushes.clear()

        GameInputState.reset()
        assertEquals(1, pushes.size)
        assertEquals(Push(0f, 0f, 0f, 0f, 0), pushes.last())

        // Reset again while neutral sends nothing redundant.
        GameInputState.reset()
        assertEquals(1, pushes.size)

        // The same button press as before reset must still be delivered.
        GameInputState.setButton(Input.A, true)
        assertEquals(2, pushes.size)
        assertEquals(Input.A, pushes.last().buttons)
    }

    @Test
    fun releaseAllButtonsClearsButtonsAndSticksAndPushesNeutral() {
        GameInputState.setButton(Input.A, true)
        GameInputState.setTouchStick(left = true, x = 0.75f, y = 0.25f)
        GameInputState.setTouchStick(left = false, x = -0.5f, y = 0.5f)
        assertEquals(3, pushes.size)
        pushes.clear()

        GameInputState.releaseAllButtons()
        assertEquals(1, pushes.size)
        assertEquals(Push(0f, 0f, 0f, 0f, 0), pushes.last())
        assertEquals(0, GameInputState.buttons)
        assertEquals(0f, GameInputState.lx, 0f)
        assertEquals(0f, GameInputState.ry, 0f)

        GameInputState.releaseAllButtons()
        assertEquals("already released sends nothing", 1, pushes.size)
    }

    @Test
    fun staleAxisDigitalLatchCannotSurviveKeyReleaseAndReleaseAllButtons() {
        val mappings = mapOf(Input.UP to "a:30:1")
        val pressed = mapOf(30 to 0.8f)
        GameInputState.onJoystickMove({ pressed[it] ?: 0f }, mappings, LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(Input.UP, GameInputState.buttons)
        // A separate key/button releases the bit, leaving the axis latch set; then releaseAllButtons
        // with no active buttons/sticks must still clear that latch.
        GameInputState.setButton(Input.UP, false)
        assertEquals(0, GameInputState.buttons)
        GameInputState.releaseAllButtons()
        val belowPressAboveRelease = mapOf(30 to 0.45f)
        GameInputState.onJoystickMove({ belowPressAboveRelease[it] ?: 0f }, mappings, LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals("stale axis latch must not survive releaseAllButtons", 0, GameInputState.buttons and Input.UP)
    }

    @Test
    fun analogTriggerFallbackPressesOnAxisWithHysteresisAndDontChatter() {
        val mappings = emptyMap<Int, String>()
        fun move(lt: Float = 0f, rt: Float = 0f, brake: Float = 0f, gas: Float = 0f) {
            val axes = mapOf(
                AXIS_LTRIGGER to lt, AXIS_RTRIGGER to rt, AXIS_BRAKE to brake, AXIS_GAS to gas,
            )
            GameInputState.onJoystickMove({ axes[it] ?: 0f }, mappings, LaunchSystems.PSP, PspRightStick.OFF)
        }
        move(lt = 0.34f)
        assertEquals("below press threshold", 0, GameInputState.buttons)
        move(lt = 0.36f)
        assertEquals(Input.L2, GameInputState.buttons and Input.L2)
        // Holds through the hysteresis band, releases only below 0.25.
        move(lt = 0.30f)
        assertEquals(Input.L2, GameInputState.buttons and Input.L2)
        move(lt = 0.26f)
        assertEquals(Input.L2, GameInputState.buttons and Input.L2)
        move(lt = 0.24f)
        assertEquals(0, GameInputState.buttons and Input.L2)
        // After release, 0.34 is again below the press threshold: no chatter.
        move(lt = 0.34f)
        assertEquals(0, GameInputState.buttons and Input.L2)
        move(lt = 0.36f)
        assertEquals(Input.L2, GameInputState.buttons and Input.L2)
        move(lt = 0f)

        // BRAKE is the alternative L2 axis, RTRIGGER/GAS drive R2.
        move(brake = 0.5f)
        assertEquals(Input.L2, GameInputState.buttons and Input.L2)
        move(brake = 0f)
        assertEquals(0, GameInputState.buttons)
        move(rt = 0.5f)
        assertEquals(Input.R2, GameInputState.buttons and Input.R2)
        move(rt = 0f)
        move(gas = 0.5f)
        assertEquals(Input.R2, GameInputState.buttons and Input.R2)
        move(gas = 0f)
        assertEquals(0, GameInputState.buttons)
        move(lt = 0.6f, rt = 0.6f)
        assertEquals(Input.L2 or Input.R2, GameInputState.buttons)
    }

    @Test
    fun analogTriggerFallbackRespectsConsumedHotkeyModifierAndReleasesCleanly() {
        val bothHigh = mapOf(AXIS_LTRIGGER to 0.8f, AXIS_RTRIGGER to 0.8f)
        val rest = mapOf(AXIS_LTRIGGER to 0f, AXIS_RTRIGGER to 0f)
        GameInputState.consumedHotkeyKeys = setOf(KEYCODE_BUTTON_L2, KEYCODE_BUTTON_R2)
        GameInputState.onJoystickMove({ bothHigh[it] ?: 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals("consumed L2/R2 fallback must not reach the game", 0, GameInputState.buttons)
        // Releasing consumption while the triggers stay pulled lets the fallback press cleanly.
        GameInputState.consumedHotkeyKeys = emptySet()
        GameInputState.onJoystickMove({ bothHigh[it] ?: 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(Input.L2 or Input.R2, GameInputState.buttons)
        // Consuming one trigger clears only that held fallback bit.
        GameInputState.consumedHotkeyKeys = setOf(KEYCODE_BUTTON_L2)
        GameInputState.onJoystickMove({ bothHigh[it] ?: 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals("L2 cleared while R2 remains held", Input.R2, GameInputState.buttons)
        // Un-consuming re-presses L2 from the still-pulled analog axis.
        GameInputState.consumedHotkeyKeys = emptySet()
        GameInputState.onJoystickMove({ bothHigh[it] ?: 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(Input.L2 or Input.R2, GameInputState.buttons)
        GameInputState.onJoystickMove({ rest[it] ?: 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(0, GameInputState.buttons)
    }

    @Test
    fun explicitTriggerAxisBindingSuppressesFallback() {
        val mappings = mapOf(
            Input.L2 to "a:$AXIS_LTRIGGER:1",
            Input.R2 to "a:$AXIS_RTRIGGER:1",
        )
        val axes = mapOf(AXIS_LTRIGGER to 0.36f, AXIS_RTRIGGER to 0.36f)
        GameInputState.onJoystickMove({ axes[it] ?: 0f }, mappings, LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals("explicit binding uses its 0.5 press threshold, not fallback 0.35", 0, GameInputState.buttons)
        val high = mapOf(AXIS_LTRIGGER to 0.55f, AXIS_RTRIGGER to 0.55f)
        GameInputState.onJoystickMove({ high[it] ?: 0f }, mappings, LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(Input.L2 or Input.R2, GameInputState.buttons)
    }

    @Test
    fun analogTriggerFallbackOrsSafelyWithPhysicalKeyAndReleaseAll() {
        val axesHigh = mapOf(AXIS_LTRIGGER to 0.8f)
        val axesRest = mapOf(AXIS_LTRIGGER to 0f)
        // Physical L2 key held; analog drops: key keeps the bit.
        GameInputState.setButton(Input.L2, true)
        GameInputState.onJoystickMove({ axesHigh[it] ?: 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(Input.L2, GameInputState.buttons and Input.L2)
        GameInputState.onJoystickMove({ axesRest[it] ?: 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals("physical key keeps L2 held", Input.L2, GameInputState.buttons and Input.L2)
        GameInputState.setButton(Input.L2, false)
        assertEquals("key released with analog already up", 0, GameInputState.buttons and Input.L2)

        // Analog held, key down then up: fallback keeps the bit.
        GameInputState.onJoystickMove({ axesHigh[it] ?: 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(Input.L2, GameInputState.buttons and Input.L2)
        GameInputState.setButton(Input.L2, true)
        GameInputState.setButton(Input.L2, false)
        assertEquals("analog fallback keeps L2 held after key release", Input.L2, GameInputState.buttons and Input.L2)
        GameInputState.onJoystickMove({ axesRest[it] ?: 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(0, GameInputState.buttons and Input.L2)

        // releaseAllButtons clears both the key and any latched fallback.
        GameInputState.onJoystickMove({ axesHigh[it] ?: 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(Input.L2, GameInputState.buttons)
        GameInputState.releaseAllButtons()
        assertEquals(0, GameInputState.buttons)
        GameInputState.onJoystickMove({ axesRest[it] ?: 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals("no stale trigger latch survives releaseAllButtons", 0, GameInputState.buttons)
    }

    @Test
    fun rightStickFallsBackToRxRyWhenZRzAbsent() {
        val mappings = mapOf(
            Input.RS_UP to "a:$AXIS_RZ:0",
            Input.RS_DOWN to "a:$AXIS_RZ:1",
            Input.RS_LEFT to "a:$AXIS_Z:0",
            Input.RS_RIGHT to "a:$AXIS_Z:1",
        )
        // A pad that exposes right stick on RX/RY only: no Z/RZ motion ranges.
        val rxOnly = object : GameInputState.AxisValues {
            override fun value(axis: Int): Float = when (axis) {
                AXIS_RX -> 0.7f
                AXIS_RY -> -0.6f
                else -> 0f
            }
            override fun hasAxis(axis: Int): Boolean =
                axis == AXIS_X || axis == AXIS_Y || axis == AXIS_RX || axis == AXIS_RY ||
                    axis == AXIS_LTRIGGER || axis == AXIS_RTRIGGER
        }
        GameInputState.onJoystickMove(rxOnly, mappings, LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(0.7f, GameInputState.rx, 0f)
        assertEquals(-0.6f, GameInputState.ry, 0f)

        // With no bindings the default Z/RZ axes resolve to RX/RY too.
        GameInputState.reset()
        GameInputState.onJoystickMove(rxOnly, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(0.7f, GameInputState.rx, 0f)
        assertEquals(-0.6f, GameInputState.ry, 0f)

        // When Z/RZ are present they win over RX/RY.
        val zPresent = object : GameInputState.AxisValues {
            override fun value(axis: Int): Float = when (axis) {
                AXIS_Z -> -0.3f
                AXIS_RZ -> 0.4f
                AXIS_RX -> 0.9f
                AXIS_RY -> -0.9f
                else -> 0f
            }
            override fun hasAxis(axis: Int): Boolean = axis != AXIS_RX && axis != AXIS_RY || axis == AXIS_Z || axis == AXIS_RZ
        }
        GameInputState.onJoystickMove(zPresent, mappings, LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(-0.3f, GameInputState.rx, 0f)
        assertEquals(0.4f, GameInputState.ry, 0f)
    }

    @Suppress("DEPRECATION")
    @Test
    fun n64DigitalCButtonsAlsoReadRxRyWhenZRzAbsent() {
        val mappings = mapOf(
            Input.RS_UP to "a:$AXIS_RZ:0",
            Input.RS_RIGHT to "a:$AXIS_Z:1",
        )
        val rxOnly = object : GameInputState.AxisValues {
            override fun value(axis: Int): Float = when (axis) {
                AXIS_RX -> 0.9f
                AXIS_RY -> -0.9f
                else -> 0f
            }
            override fun hasAxis(axis: Int): Boolean = axis == AXIS_X || axis == AXIS_Y || axis == AXIS_RX || axis == AXIS_RY
        }
        GameInputState.onJoystickMove(rxOnly, mappings, "Nintendo 64", PspRightStick.OFF)
        assertTrue("right on RX drives RS_RIGHT C-button", (GameInputState.buttons and Input.RS_RIGHT) != 0)
        assertTrue("up on RY drives RS_UP C-button", (GameInputState.buttons and Input.RS_UP) != 0)
    }

    @Test
    fun perMotionEventPathDoesNotAllocate() {
        val bean = java.lang.management.ManagementFactory.getThreadMXBean() as? com.sun.management.ThreadMXBean
        if (bean == null || !bean.isThreadAllocatedMemorySupported) return
        val axes = object : GameInputState.AxisValues {
            override fun value(axis: Int): Float = when (axis) {
                AXIS_RX -> 0.4f
                AXIS_LTRIGGER -> 0.5f
                else -> 0f
            }
            override fun hasAxis(axis: Int): Boolean = axis == AXIS_X || axis == AXIS_Y || axis == AXIS_RX || axis == AXIS_LTRIGGER
        }
        val mappings = emptyMap<Int, String>()
        // Warm up JIT and all cached lookups.
        repeat(20000) { GameInputState.onJoystickMove(axes, mappings, LaunchSystems.PSP, PspRightStick.OFF) }
        val threadId = Thread.currentThread().id
        // Take the quietest of three windows: ThreadMXBean also counts occasional
        // JVM JIT/TLAB accounting work on the thread. A real per-event allocation
        // (boxed Integer, FloatArray, etc.) is at least 16 bytes on every event.
        var best = Long.MAX_VALUE
        val windows = LongArray(3)
        for (w in 0 until 3) {
            val before = bean.getThreadAllocatedBytes(threadId)
            repeat(5000) { GameInputState.onJoystickMove(axes, mappings, LaunchSystems.PSP, PspRightStick.OFF) }
            val allocated = bean.getThreadAllocatedBytes(threadId) - before
            windows[w] = allocated
            if (allocated < best) best = allocated
        }
        assertTrue(
            "per-motion-event path allocated windows=${windows.toList()} bytes over 5000 events (pushes=${pushes.size})",
            best < 4L * 5000,
        )
    }

    companion object {
        // Android view.MotionEvent axis constants, as the platform reports them.
        const val AXIS_X = 0
        const val AXIS_Y = 1
        const val AXIS_Z = 11
        const val AXIS_RX = 12
        const val AXIS_RY = 13
        const val AXIS_RZ = 14
        const val AXIS_LTRIGGER = 17
        const val AXIS_RTRIGGER = 18
        const val AXIS_GAS = 22
        const val AXIS_BRAKE = 23
        const val KEYCODE_BUTTON_L2 = 104
        const val KEYCODE_BUTTON_R2 = 105
    }

    @Test
    fun unchangedHotkeyAxisMovesDoNotBumpVersionOrPush() {
        var callbacks = 0
        GameInputState.onHotkeyKeysChanged = { callbacks++ }
        val triggerOnly = mapOf(17 to 1f)
        GameInputState.onJoystickMove({ triggerOnly[it] ?: 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        val version = GameInputState.hotkeyKeysVersion
        val pushesAfterFirst = pushes.size
        assertTrue("trigger should be a held hotkey token", GameInputState.hotkeyKeys.isNotEmpty())
        assertEquals(1, callbacks)

        repeat(5) {
            GameInputState.onJoystickMove({ triggerOnly[it] ?: 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        }
        assertEquals("unchanged axes keep the token version", version, GameInputState.hotkeyKeysVersion)
        assertEquals("unchanged axes don't re-notify hotkeys", 1, callbacks)
        assertEquals("identical neutral sticks aren't pushed", pushesAfterFirst, pushes.size)

        GameInputState.onJoystickMove({ 0f }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF)
        assertEquals(version + 1, GameInputState.hotkeyKeysVersion)
        assertEquals(2, callbacks)
        assertTrue(GameInputState.hotkeyKeys.isEmpty())
    }
}
