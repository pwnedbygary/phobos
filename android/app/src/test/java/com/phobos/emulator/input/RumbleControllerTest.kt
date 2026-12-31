package com.phobos.emulator.input

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class RumbleControllerTest {
    private class FakeOutput : RumbleController.RumbleOutput {
        val starts = mutableListOf<Pair<Int, Int>>()
        var cancels = 0

        override fun start(strongAmplitude: Int, weakAmplitude: Int) {
            starts += strongAmplitude to weakAmplitude
        }

        override fun cancel() {
            cancels++
        }
    }

    @Test
    fun packedWordUnpacksStrongHighAndWeakLow() {
        val packed = RumbleMotors.pack(0xABCD, 0x1234)
        assertEquals(0xABCD1234.toInt(), packed)
        assertEquals(0xABCD, RumbleMotors.strong(packed))
        assertEquals(0x1234, RumbleMotors.weak(packed))
        assertEquals(65535, RumbleMotors.strong(RumbleMotors.pack(65535, 0)))
        assertEquals(65535, RumbleMotors.weak(RumbleMotors.pack(0, 65535)))
        // Out-of-range inputs clamp instead of corrupting the other motor.
        assertEquals(65535, RumbleMotors.strong(RumbleMotors.pack(0x1FFFF, 0)))
        assertEquals(0, RumbleMotors.weak(RumbleMotors.pack(0x1FFFF, -5)))
        assertEquals(0, RumbleMotors.amplitude(0))
        assertEquals(1, RumbleMotors.amplitude(1))
        assertEquals(255, RumbleMotors.amplitude(65535))
    }

    @Test
    fun combinedAmplitudeWeightsStrong75Weak25AndClampsNonzero() {
        assertEquals(0, RumbleMotors.combined(0, 0))
        assertEquals(191, RumbleMotors.combined(255, 0))
        assertEquals(64, RumbleMotors.combined(0, 255))
        assertEquals(128, RumbleMotors.combined(128, 128))
        assertEquals(255, RumbleMotors.combined(255, 255))
        assertEquals(1, RumbleMotors.combined(1, 0))
        assertEquals(1, RumbleMotors.combined(0, 1))
        assertTrue("large motor must dominate", RumbleMotors.combined(255, 0) > RumbleMotors.combined(0, 255))
    }

    @Test
    fun sustainedWaveformRepeatsIndefinitelyAndDoesNotDecay() {
        val waveform = RumbleWaveform.sustained(200)
        assertEquals(0, waveform.repeat)
        assertTrue("sustained cycle is far longer than the old 0.7 s cutoff", waveform.timings.last() > 700)
        assertEquals(200, waveform.amplitudes.last())
        // No decaying tail entries.
        assertEquals(2, waveform.amplitudes.size)
    }

    @Test
    fun sustainedRumbleStaysActiveBeyondPreviousCutoff() {
        val output = FakeOutput()
        val controller = RumbleController(output)
        val packed = RumbleMotors.pack(0xFFFF, 0xFFFF)
        // 100 polls at 16 ms = 1.6 s, over twice the old 0.7 s decaying hit envelope.
        repeat(100) { controller.update(packed) }
        assertTrue(controller.isActive)
        assertEquals("one sustained start, no restarts for unchanged motors", 1, output.starts.size)
        assertEquals(0, output.cancels)
    }

    @Test
    fun zeroMotorsOrPauseCancelsImmediately() {
        val output = FakeOutput()
        val controller = RumbleController(output)
        val packed = RumbleMotors.pack(60000, 30000)

        controller.update(packed)
        assertTrue(controller.isActive)
        assertEquals(1, output.starts.size)

        controller.update(0)
        assertFalse(controller.isActive)
        assertEquals(1, output.cancels)
        controller.update(0)
        assertEquals("idle zero updates do not spam cancel", 1, output.cancels)

        controller.update(packed, enabled = true)
        assertEquals(2, output.starts.size)
        controller.update(packed, enabled = false)
        assertFalse(controller.isActive)
        assertEquals(2, output.cancels)

        // Re-enable restarts cleanly.
        controller.update(packed, enabled = true)
        assertTrue(controller.isActive)
        assertEquals(3, output.starts.size)
        controller.stop()
        assertFalse(controller.isActive)
        assertEquals(3, output.cancels)
    }

    @Test
    fun strongAndWeakScaleProportionallyAndOnlySignificantChangesRestart() {
        val output = FakeOutput()
        val controller = RumbleController(output, updateThreshold = 12)

        controller.updateMotors(65535, 0)
        assertEquals(listOf(255 to 0), output.starts)

        controller.updateMotors(0, 65535)
        assertEquals(listOf(255 to 0, 0 to 255), output.starts)

        controller.updateMotors(65535, 65535)
        assertEquals(listOf(255 to 0, 0 to 255, 255 to 255), output.starts)

        // Tiny delta (< threshold) does not restart the waveform.
        controller.updateMotors(65535, 64000)
        assertEquals(3, output.starts.size)

        // Significant delta restarts with the new amplitude.
        controller.updateMotors(30000, 65535)
        assertEquals(4, output.starts.size)
        assertEquals(117 to 255, output.starts.last())
    }
}
