package com.phobos.emulator.ui.carts

import com.google.android.filament.Engine
import kotlin.math.abs
import kotlin.math.atan
import kotlin.math.cos
import kotlin.math.sin
import kotlin.math.sqrt
import kotlin.math.tan

/**
 * The camera framing the live view and the offscreen card renderer share.
 *
 * The baked shells differ a lot in size (a Game Boy cart is 48 units tall, an AES cart 190), so a fixed distance - the
 * 420 units both renderers started with - framed the small carts as a speck and cropped the big ones. The distance
 * comes from the shell's world bounding box instead, and the camera looks slightly down at the box's centre and orbits
 * it about the glTF up axis (Y).
 *
 * World means world: [com.google.android.filament.RenderableManager.getAxisAlignedBoundingBox] is an *object-space*
 * box (gltfio passes the primitive's box through unchanged), so a node transform - `tape.glb`'s `dark.001` carries a
 * (0, 0, 8.2) translation - only shows up when the box is transformed by the entity's
 * [com.google.android.filament.TransformManager] world matrix. [bounds] does exactly that, and the two-node case in
 * CartFramingTest pins it (the union of the raw boxes is the bug being avoided).
 */
internal object CartFraming {

    /** Vertical field of view of both cameras; the live one derives its horizontal FOV from the surface's aspect. */
    const val FOV_DEGREES = 45.0

    /** A little air around the shell, so it never touches the frame's edge. */
    private const val MARGIN = 1.12

    /** Breathing room when zooming in so all 8 AABB corners stay inside rounded-rect clips and rectangular viewports. */
    const val ZOOM_MARGIN = 1.08

    /** How far above the shell's centre the camera sits, as a fraction of [distance]: a slight three-quarter view. */
    const val ELEVATION = 0.30

    /** One renderable: its object-space AABB and the world matrix of the entity that carries it (column-major). */
    internal class Part(val center: FloatArray, val half: FloatArray, val world: FloatArray)

    /**
     * World AABB of an object-space box under [world] (column-major 4x4), as `[centre x, y, z, half x, y, z]`.
     * All eight corners are transformed and re-boxed, so a pure translation moves the box exactly and a rotation
     * grows it to the smallest axis-aligned box that contains it.
     */
    internal fun transformAabb(center: FloatArray, half: FloatArray, world: FloatArray): FloatArray {
        var minX = Float.MAX_VALUE
        var minY = Float.MAX_VALUE
        var minZ = Float.MAX_VALUE
        var maxX = -Float.MAX_VALUE
        var maxY = -Float.MAX_VALUE
        var maxZ = -Float.MAX_VALUE
        for (corner in 0 until 8) {
            val sx = if (corner and 1 == 0) -half[0] else half[0]
            val sy = if (corner and 2 == 0) -half[1] else half[1]
            val sz = if (corner and 4 == 0) -half[2] else half[2]
            val x = center[0] + sx
            val y = center[1] + sy
            val z = center[2] + sz
            val wx = world[0] * x + world[4] * y + world[8] * z + world[12]
            val wy = world[1] * x + world[5] * y + world[9] * z + world[13]
            val wz = world[2] * x + world[6] * y + world[10] * z + world[14]
            minX = minOf(minX, wx)
            maxX = maxOf(maxX, wx)
            minY = minOf(minY, wy)
            maxY = maxOf(maxY, wy)
            minZ = minOf(minZ, wz)
            maxZ = maxOf(maxZ, wz)
        }
        return floatArrayOf(
            (minX + maxX) / 2f, (minY + maxY) / 2f, (minZ + maxZ) / 2f,
            (maxX - minX) / 2f, (maxY - minY) / 2f, (maxZ - minZ) / 2f,
        )
    }

    /** Union of the parts' world AABBs as `[centre x, y, z, half x, y, z]`, or null when there are no parts. */
    internal fun bounds(parts: List<Part>): FloatArray? {
        if (parts.isEmpty()) return null
        var minX = Float.MAX_VALUE
        var minY = Float.MAX_VALUE
        var minZ = Float.MAX_VALUE
        var maxX = -Float.MAX_VALUE
        var maxY = -Float.MAX_VALUE
        var maxZ = -Float.MAX_VALUE
        for (part in parts) {
            val w = transformAabb(part.center, part.half, part.world)
            minX = minOf(minX, w[0] - w[3])
            maxX = maxOf(maxX, w[0] + w[3])
            minY = minOf(minY, w[1] - w[4])
            maxY = maxOf(maxY, w[1] + w[4])
            minZ = minOf(minZ, w[2] - w[5])
            maxZ = maxOf(maxZ, w[2] + w[5])
        }
        return floatArrayOf(
            (minX + maxX) / 2f, (minY + maxY) / 2f, (minZ + maxZ) / 2f,
            (maxX - minX) / 2f, (maxY - minY) / 2f, (maxZ - minZ) / 2f,
        )
    }

    /**
     * Supplies one object-space AABB plus the world matrix that carries it for an entity, or null when the entity has
     * no renderable. The engine-backed implementation lives in [engineWorldBoxes]; tests use a fake so the seam that
     * applies the world transform cannot regress back to unioning raw object-space boxes.
     */
    internal fun interface WorldBoxSource {
        fun worldBox(entity: Int): Part?
    }

    /** The world bounds of the renderables in [entities], each box carried by its entity's world transform. */
    internal fun bounds(source: WorldBoxSource, entities: IntArray): FloatArray? {
        val parts = mutableListOf<Part>()
        for (e in entities) parts += source.worldBox(e) ?: continue
        return bounds(parts)
    }

    /** The engine-backed [WorldBoxSource]: the renderable's object-space box carried by its node's world matrix. */
    internal fun engineWorldBoxes(engine: Engine): WorldBoxSource = WorldBoxSource { e ->
        val rm = engine.renderableManager
        val tm = engine.transformManager
        if (!rm.hasComponent(e)) return@WorldBoxSource null
        val box = runCatching { rm.getAxisAlignedBoundingBox(rm.getInstance(e)) }.getOrNull()
            ?: return@WorldBoxSource null
        val world = runCatching {
            FloatArray(16).also { tm.getWorldTransform(tm.getInstance(e), it) }
        }.getOrNull() ?: return@WorldBoxSource null
        Part(box.center, box.halfExtent, world)
    }

    /** Convenience for the renderers: the engine's world bounds over [entities]. */
    fun bounds(engine: Engine, entities: IntArray): FloatArray? = bounds(engineWorldBoxes(engine), entities)

    /**
     * Distance that fits a bounding sphere of [halfExtents] into the view at [aspect] (width / height). Both the
     * vertical and the horizontal field of view are fitted: a portrait surface (aspect < 1) is tighter across than up,
     * so it needs the camera further away than the vertical-only fit would put it.
     */
    fun distance(halfExtents: FloatArray, aspect: Double = 1.0): Double =
        distance(halfExtents, aspect, minDistance = 1.0)

    /**
     * Distance that fits [halfExtents] into the view at [aspect], clamped to at least [minDistance].
     * Cartouche's metre-scale consoles and exported media (0.06–0.37 m) pass a small [minDistance]
     * so they frame tightly instead of clamping at 1.0.
     */
    fun distance(halfExtents: FloatArray, aspect: Double = 1.0, minDistance: Double): Double {
        val radius = sqrt(
            halfExtents[0].toDouble() * halfExtents[0] + halfExtents[1].toDouble() * halfExtents[1] +
                halfExtents[2].toDouble() * halfExtents[2],
        )
        val verticalHalf = Math.toRadians(FOV_DEGREES / 2.0)
        val horizontalHalf = atan(tan(verticalHalf) * aspect.coerceAtLeast(1e-3))
        val tightest = minOf(sin(verticalHalf), sin(horizontalHalf))
        // A degenerate (empty) box must not put the camera inside the shell.
        return (radius / tightest * MARGIN).coerceAtLeast(minDistance)
    }

    /** Near plane for a camera [distance] away: small enough for the nearest face, far out of the way. */
    fun near(distance: Double): Double = (distance * 0.02).coerceAtLeast(0.002)

    /**
     * Closest camera distance at which every corner of the axis-aligned box with [halfExtents]
     * stays inside the perspective viewport (with [margin] breathing room) and safely in front
     * of the near plane for the spherical orbit view ([yawRad], [pitchRad]).
     */
    fun minUnclippedDistance(
        halfExtents: FloatArray,
        aspect: Double = 1.0,
        yawRad: Double = 0.0,
        pitchRad: Double = 0.0,
        minDistance: Double = 0.05,
        margin: Double = ZOOM_MARGIN,
    ): Double {
        val hx = abs(halfExtents[0].toDouble())
        val hy = abs(halfExtents[1].toDouble())
        val hz = abs(halfExtents[2].toDouble())
        val cosY = cos(yawRad)
        val sinY = sin(yawRad)
        val cosP = cos(pitchRad)
        val sinP = sin(pitchRad)
        val dirX = sinY * cosP
        val dirY = sinP
        val dirZ = cosY * cosP
        val rightX = cosY
        val rightZ = -sinY
        val upX = -sinY * sinP
        val upY = cosP
        val upZ = -cosY * sinP
        val tanV = tan(Math.toRadians(FOV_DEGREES / 2.0))
        val tanH = tanV * aspect.coerceAtLeast(1e-3)
        var required = minDistance
        for (sx in doubleArrayOf(-1.0, 1.0)) {
            val vx = sx * hx
            for (sy in doubleArrayOf(-1.0, 1.0)) {
                val vy = sy * hy
                for (sz in doubleArrayOf(-1.0, 1.0)) {
                    val vz = sz * hz
                    val x = vx * rightX + vz * rightZ
                    val y = vx * upX + vy * upY + vz * upZ
                    val zTowardCam = vx * dirX + vy * dirY + vz * dirZ
                    val dVert = zTowardCam + (abs(y) * margin) / tanV
                    val dHoriz = zTowardCam + (abs(x) * margin) / tanH
                    val dNear = zTowardCam * 1.15 + 0.01
                    required = maxOf(required, dVert, dHoriz, dNear)
                }
            }
        }
        return required.coerceAtLeast(minDistance)
    }

    /** Far plane for a camera [distance] away: past the whole shell and its skybox. */
    fun far(distance: Double): Double = distance * 8.0 + 1000.0

    /**
     * The camera position for an orbit about the shell's centre at [distance]: the live view's eye for an orbit
     * [angle] (radians) about the glTF up axis (Y), raised by [elevation] * distance.
     *
     * Caveat kept explicit: this orbits the bounding box's centre, not the glTF root/pivot. For a shell whose pivot is
     * at the origin but whose content is not centred (a "diorama"), the shell reads centred on screen but it is not
     * rotating about its authored pivot; integration work for those assets is tracked separately.
     */
    fun orbitEye(center: FloatArray, distance: Double, angle: Double, elevation: Double = ELEVATION): DoubleArray =
        doubleArrayOf(
            center[0] + sin(angle) * distance,
            center[1] + distance * elevation,
            center[2] + cos(angle) * distance,
        )

    /** Spherical orbit eye around [center] at [distance], [yawRad] from +Z, and [pitchRad] above the XZ plane. */
    fun orbitEyeSpherical(center: FloatArray, distance: Double, yawRad: Double, pitchRad: Double): DoubleArray {
        val cosP = cos(pitchRad)
        return doubleArrayOf(
            center[0] + sin(yawRad) * cosP * distance,
            center[1] + sin(pitchRad) * distance,
            center[2] + cos(yawRad) * cosP * distance,
        )
    }
}
