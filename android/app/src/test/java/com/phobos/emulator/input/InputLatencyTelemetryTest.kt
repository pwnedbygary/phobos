package com.phobos.emulator.input

import com.phobos.emulator.PhobosCore.Input
import com.phobos.emulator.launch.LaunchSystems
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

/**
 * Opt-in Android eventTime -> JNI arrival age plumbing: when debug.phobos.ps1.input_latency_log is
 * off, dispatch carries no timestamp (zero value, so the core's un-timed setInput path runs); when
 * on, KeyEvent and MotionEvent paths carry event.eventTime with no per-event allocation.
 */
class InputLatencyTelemetryTest {
    private val eventTimes = mutableListOf<Long>()
    private lateinit var savedCoreInput: GameInputState.CoreInput
    private var savedLatencyEnabled = false

    private val mappings = mapOf(Input.A to "k:96")

    private val gameKeys = GameKeys(object : GameKeys.Screen {
        override fun controls() = ActiveControls(mappings, emptyMap())
        override fun paused() = false
        override fun editing() = false
        override fun fastForwardToggled() = false
        override fun zxKeyToBind(): String? = null
        override fun bindZxKey(key: String, bit: Int) {}
        override fun hotkey(action: String): Boolean = false
        override fun stopFastForward() {}
        override fun frameAdvanceHeld(held: Boolean) {}
        override fun slowMotionHeld(held: Boolean) {}
    })

    private val window = WindowKeys(object : WindowKeys.App {
        override fun gameKeys(): KeyHandler? = gameKeys
        override fun gameKeysHolding(keyCode: Int): KeyHandler? = gameKeys
        override fun swappedAway() = false
        override fun gameScreenShown() = true
        override fun hotkeys(): Map<String, List<List<Int>>> = emptyMap()
        override fun heldAxes(): Set<Int> = emptySet()
        override fun swapBackToGame() {}
        override fun showScreensaver() {}
        override fun pagesTakeBack() = true
    })

    @Before
    fun start() {
        savedLatencyEnabled = InputLatencyLog.enabled
        savedCoreInput = GameInputState.coreInput
        InputLatencyLog.enabled = true
        GameInputState.reset()
        eventTimes.clear()
        GameInputState.coreInput = GameInputState.CoreInput { _, _, _, _, _, eventTimeMs ->
            eventTimes += eventTimeMs
        }
    }

    @After
    fun stop() {
        InputLatencyLog.enabled = false
        GameInputState.reset()
        GameInputState.coreInput = savedCoreInput
        InputLatencyLog.enabled = savedLatencyEnabled
    }

    @Test
    fun disabledProbeCarriesNoTimestampForKeysOrMotion() {
        InputLatencyLog.enabled = false
        GameInputState.reset()
        eventTimes.clear()
        GameInputState.setButton(Input.A, true, 111_000L)
        GameInputState.onJoystickMove({ axis ->
            when (axis) {
                android.view.MotionEvent.AXIS_X -> 0.5f
                else -> 0f
            }
        }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF, 222_000L)
        assertTrue("expected core pushes", eventTimes.isNotEmpty())
        assertTrue("all un-timed pushes when probe is off: $eventTimes", eventTimes.all { it == 0L })
    }

    @Test
    fun enabledProbeCarriesAndroidEventTimeThroughKeyAndMotionPaths() {
        GameInputState.setButton(Input.A, true, 111_000L)
        assertEquals(111_000L, eventTimes.last())
        GameInputState.setButton(Input.A, false, 112_000L)
        assertEquals(112_000L, eventTimes.last())

        val beforeMotion = eventTimes.size
        GameInputState.onJoystickMove({ axis ->
            when (axis) {
                android.view.MotionEvent.AXIS_X -> 0.75f
                else -> 0f
            }
        }, emptyMap(), LaunchSystems.PSP, PspRightStick.OFF, 222_000L)
        assertTrue(eventTimes.size > beforeMotion)
        assertTrue("motion pushes carry eventTime: ${eventTimes.drop(beforeMotion)}",
            eventTimes.drop(beforeMotion).all { it == 222_000L })

        // Touch-overlay updates have no Android eventTime: they must not reuse the stale motion timestamp.
        val beforeTouch = eventTimes.size
        GameInputState.setTouchStick(left = true, x = 0.2f, y = 0.1f)
        assertEquals(0L, eventTimes.drop(beforeTouch).last())

        // KeyEvent path through GameKeys -> GameInputState and through WindowKeys -> GameKeys.
        GameInputState.reset()
        eventTimes.clear()
        assertTrue(gameKeys.onKey(96, true, 0, 333_000L))
        assertEquals(333_000L, eventTimes.last())
        gameKeys.onKey(96, false, 0, 334_000L)
        assertEquals(334_000L, eventTimes.last())

        GameInputState.reset()
        eventTimes.clear()
        assertTrue(window.onKey(96, true, 0, 444_000L))
        assertEquals(444_000L, eventTimes.last())
        window.onKey(96, false, 0, 445_000L)
        assertEquals(445_000L, eventTimes.last())
    }

    @Test
    fun enabledProbeAddsNoPerEventAllocation() {
        val bean = java.lang.management.ManagementFactory.getThreadMXBean() as? com.sun.management.ThreadMXBean
        if (bean == null || !bean.isThreadAllocatedMemorySupported) return
        InputLatencyLog.enabled = true
        val saved = GameInputState.coreInput
        GameInputState.coreInput = GameInputState.CoreInput { _, _, _, _, _, _ -> }
        try {
            val axes = object : GameInputState.AxisValues {
                override fun value(axis: Int): Float = if (axis == android.view.MotionEvent.AXIS_X) 0.4f else 0f
            }
            val mappings = emptyMap<Int, String>()
            repeat(20000) { GameInputState.onJoystickMove(axes, mappings, LaunchSystems.PSP, PspRightStick.OFF, 999_000L) }
            val threadId = Thread.currentThread().id
            var best = Long.MAX_VALUE
            for (w in 0 until 3) {
                val before = bean.getThreadAllocatedBytes(threadId)
                repeat(5000) { GameInputState.onJoystickMove(axes, mappings, LaunchSystems.PSP, PspRightStick.OFF, 999_000L) }
                val allocated = bean.getThreadAllocatedBytes(threadId) - before
                if (allocated < best) best = allocated
            }
            assertTrue("timed motion path allocated $best bytes over 5000 events", best < 4L * 5000)
        } finally {
            GameInputState.coreInput = saved
        }
    }
}
