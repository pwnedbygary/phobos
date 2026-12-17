package com.phobos.emulator.ui.carts

import android.view.InputDevice
import android.view.MotionEvent
import java.util.concurrent.atomic.AtomicInteger
import kotlin.math.abs

/**
 * The right stick's share of the live cart/console: while a live 3D view is on screen, the activity forwards
 * joystick motion here. Pushing left/right latches horizontal angular velocity so holding the stick spins
 * continuously; pushing up/down zooms the camera continuously in and out. Releasing to center stops motion.
 */
object CartStick {

    private const val DEADZONE = 0.15f
    private const val YAW_PER_SECOND = 2.4
    private const val ZOOM_PER_SECOND = 1.15
    internal const val MIN_ZOOM = 0.48
    internal const val MAX_ZOOM = 1.65

    private val views = AtomicInteger(0)

    /** At least one live cart or console is composed; only then does the activity consume the stick. */
    val attached: Boolean get() = views.get() > 0

    @Volatile
    var manual = false
        private set

    @Volatile
    var yaw = 0.0
        private set

    @Volatile
    var pitch = 0.0
        private set

    @Volatile
    var zoomScale = 1.0
        private set

    @Volatile
    private var minZoom: Double = MIN_ZOOM

    @Volatile
    private var axisX = 0f

    @Volatile
    private var axisY = 0f

    fun attach() {
        views.incrementAndGet()
    }

    fun detach() {
        if (views.updateAndGet { (it - 1).coerceAtLeast(0) } == 0) {
            axisX = 0f
            axisY = 0f
        }
    }

    /** A new shell starts at its default pose and zoom, turning gently again. */
    fun reset() {
        manual = false
        yaw = 0.0
        pitch = 0.0
        zoomScale = 1.0
        minZoom = MIN_ZOOM
        axisX = 0f
        axisY = 0f
    }

    /** Updates the dynamic minimum zoom floor so models cannot zoom inside the viewport or near plane. */
    fun setMinZoom(value: Double) {
        val clamped = value.coerceIn(MIN_ZOOM, MAX_ZOOM)
        minZoom = clamped
        if (zoomScale < clamped) {
            zoomScale = clamped
        }
    }

    /** The renderer's current automatic angle, added once when the user first takes the stick. */
    fun addYaw(angle: Double) {
        yaw += angle
    }

    /** Applies a touchscreen drag delta (radians) to the live 3D inspection angle. */
    fun addDrag(deltaYaw: Double, deltaPitch: Double) {
        manual = true
        yaw += deltaYaw
        pitch = (pitch + deltaPitch).coerceIn(-0.55, 0.75)
    }

    private fun rescale(value: Float): Float {
        val mag = abs(value)
        if (mag < DEADZONE) return 0f
        val normalized = ((mag - DEADZONE) / (1f - DEADZONE)).coerceIn(0f, 1f)
        return if (value < 0f) -normalized else normalized
    }

    /** Latches normalized stick deflection; returns true when either axis is actively deflected. */
    internal fun applyAxes(rawX: Float, rawY: Float): Boolean {
        val sx = rescale(rawX)
        val sy = rescale(rawY)
        axisX = sx
        axisY = sy
        if (sx == 0f && sy == 0f) return false
        if (sx != 0f) manual = true
        return true
    }

    /** Advances hold-to-rotate yaw and hold-to-zoom scale for [dtSeconds] using the latched stick state. */
    fun tick(dtSeconds: Double) {
        val dt = dtSeconds.coerceIn(0.0, 0.1)
        if (dt <= 0.0) return
        val x = axisX
        val y = axisY
        if (x != 0f) {
            manual = true
            yaw += x * YAW_PER_SECOND * dt
        }
        if (y != 0f) {
            zoomScale = (zoomScale + y * ZOOM_PER_SECOND * dt).coerceIn(minZoom, MAX_ZOOM)
        }
    }

    /**
     * Updates stick state from one joystick event. Returns false for a centred stick or a non-joystick event, so the
     * activity can leave it to the rest of the input path; active deflection stays latched for [tick].
     */
    fun onMotion(event: MotionEvent): Boolean {
        if ((event.source and InputDevice.SOURCE_JOYSTICK) == 0 || event.action != MotionEvent.ACTION_MOVE) return false
        val z = event.getAxisValue(MotionEvent.AXIS_Z)
        val rz = event.getAxisValue(MotionEvent.AXIS_RZ)
        val rx = event.getAxisValue(MotionEvent.AXIS_RX)
        val ry = event.getAxisValue(MotionEvent.AXIS_RY)
        val x = if (abs(z) >= abs(rx)) z else rx
        val y = if (abs(rz) >= abs(ry)) rz else ry
        return applyAxes(x, y)
    }
}
