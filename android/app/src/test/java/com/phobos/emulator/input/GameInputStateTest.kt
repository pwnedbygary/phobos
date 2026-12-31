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
        GameInputState.coreInput = GameInputState.CoreInput { lx, ly, rx, ry, buttons ->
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
