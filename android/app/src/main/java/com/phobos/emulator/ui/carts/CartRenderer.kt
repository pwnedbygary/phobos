package com.phobos.emulator.ui.carts

import android.content.Context
import android.graphics.SurfaceTexture
import android.view.Choreographer
import android.view.Surface
import android.view.TextureView
import com.google.android.filament.Camera
import com.google.android.filament.EntityManager
import com.google.android.filament.IndirectLight
import com.google.android.filament.LightManager
import com.google.android.filament.Renderer
import com.google.android.filament.Scene
import com.google.android.filament.Skybox
import com.google.android.filament.SwapChain
import com.google.android.filament.SwapChainFlags
import com.google.android.filament.Texture
import com.google.android.filament.View
import com.google.android.filament.Viewport
import com.google.android.filament.utils.KTX1Loader
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.sin

/**
 * The single live 3D view: one TextureView, one Filament view, rendering either a physical game
 * cartridge/disc or a platform's standalone 3D console/handheld seamlessly over Cartouche's backdrop.
 */
class CartRenderer(
    private val context: Context,
    private val textureView: TextureView,
    private val zoom: Float = 1f,
    private val studio: Boolean = true,
    private val autoSpin: Boolean = true,
    private val gentleSway: Boolean = false,
    clearColorRgb: FloatArray? = null,
    private val onSurfaceReady: () -> Unit = {},
) : TextureView.SurfaceTextureListener, Choreographer.FrameCallback {

    private data class PendingConsole(
        val modelId: String?,
        val baseYawDeg: Float,
        val basePitchDeg: Float,
        val modelZoom: Float,
    )

    private var engineOwner: CartsEngine? = null
    private var engineId = 0L
    private var renderer: Renderer? = null
    private var view: View? = null
    private var camera: Camera? = null
    private var scene: Scene? = null
    private var swapChain: SwapChain? = null
    private var nativeSurface: Surface? = null
    private var shown: CartsEngine.LoadedCart? = null
    private var shownIsMedia = false
    private var pendingConsole: PendingConsole? = null
    private val lookTextures = mutableListOf<Texture>()
    private var ibl: IndirectLight? = null
    private var iblCubemap: Texture? = null
    private var skybox: Skybox? = null
    private var skyboxCubemap: Texture? = null
    private var sun = 0
    private var fillLight = 0
    private var running = false
    private var startNanos = 0L
    private var lastFrameNanos = 0L
    private var fitDistance = 420.0
    private var lastAppliedDistance = -1.0
    private var fitHalf = floatArrayOf(60f, 60f, 20f)
    private var modelZoom = 1f
    private var centerX = 0.0
    private var centerY = 0.0
    private var centerZ = 0.0
    private var aspect = 1.0
    private var manualBaseApplied = false
    private var baseYawRad = 0.0
    private var basePitchRad = 0.29
    @Volatile private var clearColorRgb: FloatArray? = clearColorRgb?.copyOf()

    fun setClearColor(r: Float, g: Float, b: Float) {
        clearColorRgb = floatArrayOf(r, g, b)
    }

    /** Starts the lifecycle; the TextureView drives creation and teardown. */
    fun attach() {
        textureView.isOpaque = studio
        textureView.surfaceTextureListener = this
        val st = textureView.surfaceTexture
        if (textureView.isAvailable && st != null) {
            onSurfaceTextureAvailable(st, textureView.width, textureView.height)
        }
    }

    fun detach() {
        textureView.surfaceTextureListener = null
        stopLoop()
        destroyFilament()
        nativeSurface?.release()
        nativeSurface = null
    }

    /** Shows [shape] (a cart GLB name), a disc GLB when [disc] is set, or a 3D box GLB when [asBox] is set; null clears the view. */
    fun show(
        shape: String?,
        disc: Boolean = false,
        asBox: Boolean = false,
        look: LookResolver.Look? = null,
        wear: Int = 0,
        label: android.graphics.Bitmap? = null,
        baseYawDeg: Float = 0f,
        basePitchDeg: Float = 16.7f,
    ) {
        val owner = engineOwner ?: return
        if (!CartsEngine.isRunning() || CartsEngine.currentEngineId() != engineId) {
            dropReferences()
            return
        }
        val scene = scene ?: return
        pendingConsole = null
        if (shown != null && shownIsMedia && lookTextures.isNotEmpty()) {
            runCatching { CartMaterials.resetLabels(owner.engine, shown!!.entities) }
        }
        shown?.let { scene.removeEntities(it.entities) }
        shown = null
        shownIsMedia = false
        CartStick.reset()
        manualBaseApplied = false
        baseYawRad = Math.toRadians(baseYawDeg.toDouble())
        basePitchRad = Math.toRadians(basePitchDeg.toDouble())
        modelZoom = 1f
        if (shape == null) {
            if (lookTextures.isNotEmpty()) {
                val previous = lookTextures.toList()
                lookTextures.clear()
                runCatching { owner.engine.flushAndWait() }
                previous.forEach { runCatching { owner.engine.destroyTexture(it) } }
            }
            return
        }
        val shellMode = if (asBox || disc) CartGlbLabelPatch.ShellMode.OPAQUE else CartGlbLabelPatch.shellModeFor(look?.finish)
        val cart = when {
            asBox -> owner.box(shape)
            disc -> owner.disc(shape)
            else -> owner.cart(shape, shellMode)
        }
        if (cart != null) {
            scene.addEntities(cart.entities)
            val previous = lookTextures.toList()
            lookTextures.clear()
            lookTextures += CartMaterials.apply(
                owner.engine,
                cart.entities,
                if (asBox) null else look,
                if (asBox) 0 else wear,
                label,
                CartShellPalette.forShape(shape),
                shape = shape,
                context = context,
            )
            if (previous.isNotEmpty()) {
                runCatching { owner.engine.flushAndWait() }
                previous.forEach { runCatching { owner.engine.destroyTexture(it) } }
            }
            shown = cart
            shownIsMedia = true
            frameEntities(owner.engine, cart.entities)
        }
    }

    /** Shows a standalone 3D console/handheld GLB preserving its authored PBR materials and textures. */
    fun showConsole(
        modelId: String?,
        baseYawDeg: Float = 20f,
        basePitchDeg: Float = 22f,
        modelZoom: Float = 1f,
    ) {
        val owner = engineOwner
        val scene = scene
        if (owner == null || scene == null) {
            pendingConsole = PendingConsole(modelId, baseYawDeg, basePitchDeg, modelZoom)
            return
        }
        if (!CartsEngine.isRunning() || CartsEngine.currentEngineId() != engineId) {
            dropReferences()
            return
        }
        pendingConsole = null
        if (shown != null && shownIsMedia && lookTextures.isNotEmpty()) {
            runCatching { CartMaterials.resetLabels(owner.engine, shown!!.entities) }
        }
        shown?.let { scene.removeEntities(it.entities) }
        shown = null
        shownIsMedia = false
        if (lookTextures.isNotEmpty()) {
            val previous = lookTextures.toList()
            lookTextures.clear()
            runCatching { owner.engine.flushAndWait() }
            previous.forEach { runCatching { owner.engine.destroyTexture(it) } }
        }
        CartStick.reset()
        manualBaseApplied = false
        baseYawRad = Math.toRadians(baseYawDeg.toDouble())
        basePitchRad = Math.toRadians(basePitchDeg.toDouble())
        this.modelZoom = modelZoom
        if (modelId == null) return
        val console = owner.console(modelId) ?: return
        scene.addEntities(console.entities)
        shown = console
        frameEntities(owner.engine, console.entities)
    }

    private fun frameEntities(engine: com.google.android.filament.Engine, entities: IntArray) {
        CartFraming.bounds(engine, entities)?.let { b ->
            fitHalf = floatArrayOf(b[3], b[4], b[5])
            centerX = b[0].toDouble()
            centerY = b[1].toDouble()
            centerZ = b[2].toDouble()
            applyProjection()
        }
    }

    override fun onSurfaceTextureAvailable(st: SurfaceTexture, width: Int, height: Int) {
        if (CartsEngine.gameResident || renderer != null) return
        val owner = CartsEngine.get(context) ?: return
        engineOwner = owner
        engineId = owner.id
        val engine = owner.engine
        renderer = engine.createRenderer()
        view = engine.createView().apply {
            blendMode = if (studio) View.BlendMode.OPAQUE else View.BlendMode.TRANSLUCENT
        }
        camera = engine.createCamera(EntityManager.get().create())
        scene = runCatching { engine.createScene() }.getOrNull()
        setupEnvironment(engine)
        view?.scene = scene
        view?.camera = camera
        pendingConsole?.let { p ->
            pendingConsole = null
            showConsole(p.modelId, p.baseYawDeg, p.basePitchDeg, p.modelZoom)
        }
        onSurfaceReady()
        updateSurface(st, width, height)
    }

    override fun onSurfaceTextureSizeChanged(st: SurfaceTexture, width: Int, height: Int) {
        if (!CartsEngine.isRunning() || CartsEngine.currentEngineId() != engineId) return
        updateSurface(st, width, height)
    }

    override fun onSurfaceTextureDestroyed(st: SurfaceTexture): Boolean {
        stopLoop()
        destroyFilament()
        nativeSurface?.release()
        nativeSurface = null
        return true
    }

    override fun onSurfaceTextureUpdated(st: SurfaceTexture) = Unit

    private fun updateSurface(st: SurfaceTexture, width: Int, height: Int) {
        aspect = width.toDouble() / height.coerceAtLeast(1)
        applyProjection()
        view?.viewport = Viewport(0, 0, width.coerceAtLeast(1), height.coerceAtLeast(1))
        val engine = engineOwner?.engine ?: return
        if (width <= 0 || height <= 0) return
        swapChain?.let {
            runCatching { engine.flushAndWait() }
            runCatching { engine.destroySwapChain(it) }
        }
        val surface = nativeSurface ?: Surface(st).also { nativeSurface = it }
        val flags = if (studio) SwapChainFlags.CONFIG_DEFAULT else SwapChainFlags.CONFIG_TRANSPARENT
        swapChain = runCatching { engine.createSwapChain(surface, flags) }.getOrNull()
        if (!running && swapChain != null) {
            running = true
            startNanos = System.nanoTime()
            lastFrameNanos = 0L
            Choreographer.getInstance().postFrameCallback(this)
        }
    }

    override fun doFrame(frameTimeNanos: Long) {
        val owner = engineOwner ?: return
        if (!CartsEngine.isRunning() || CartsEngine.currentEngineId() != engineId) {
            stopLoop()
            dropReferences()
            return
        }
        if (!running) return
        val r = renderer ?: return
        val v = view ?: return
        val sc = swapChain ?: return
        val dt = if (lastFrameNanos == 0L) 0.0 else (frameTimeNanos - lastFrameNanos) / 1_000_000_000.0
        lastFrameNanos = frameTimeNanos
        CartStick.tick(dt)
        val t = (frameTimeNanos - startNanos) / 1_000_000_000.0
        spin(t)
        if (r.beginFrame(sc, frameTimeNanos)) {
            val rgb = clearColorRgb
            r.clearOptions = Renderer.ClearOptions().apply {
                clear = true
                clearColor = when {
                    !studio -> doubleArrayOf(0.0, 0.0, 0.0, 0.0)
                    rgb != null && rgb.size >= 3 -> doubleArrayOf(rgb[0].toDouble(), rgb[1].toDouble(), rgb[2].toDouble(), 1.0)
                    else -> doubleArrayOf(0.045, 0.04, 0.055, 1.0)
                }
            }
            r.render(v)
            r.endFrame()
        }
        Choreographer.getInstance().postFrameCallback(this)
    }

    private fun minUnclippedDistanceFor(yawRad: Double, pitchRad: Double): Double =
        CartFraming.minUnclippedDistance(
            halfExtents = fitHalf,
            aspect = aspect,
            yawRad = yawRad,
            pitchRad = pitchRad,
            minDistance = 0.05,
        )

    private fun applyProjection() {
        fitDistance = CartFraming.distance(fitHalf, aspect, minDistance = 0.05) *
            zoom.coerceIn(0.5f, 2f) * modelZoom.coerceIn(0.5f, 2f)
        val minUnclipped = minUnclippedDistanceFor(baseYawRad, basePitchRad)
        if (CartStick.attached && fitDistance > 0.0) {
            val minZoom = (minUnclipped / fitDistance).coerceIn(CartStick.MIN_ZOOM, CartStick.MAX_ZOOM)
            CartStick.setMinZoom(minZoom)
        }
        lastAppliedDistance = -1.0
        updateDistanceProjection(maxOf(fitDistance, minUnclipped))
    }

    private fun updateDistanceProjection(distance: Double) {
        if (abs(distance - lastAppliedDistance) <= 1e-4) return
        lastAppliedDistance = distance
        camera?.setProjection(
            CartFraming.FOV_DEGREES,
            aspect,
            CartFraming.near(distance),
            CartFraming.far(distance),
        )
    }

    private fun spin(t: Double) {
        val stick = CartStick
        val auto = t * 0.5
        val yaw: Double
        val pitch: Double
        if (stick.manual) {
            if (!manualBaseApplied) {
                stick.addYaw(if (autoSpin) auto else baseYawRad)
                manualBaseApplied = true
            }
            yaw = stick.yaw
            pitch = (basePitchRad + stick.pitch).coerceIn(-0.45, 1.15)
        } else {
            manualBaseApplied = false
            yaw = when {
                autoSpin -> auto
                gentleSway -> baseYawRad + sin(t * 0.85) * 0.08
                else -> baseYawRad
            }
            pitch = if (gentleSway) basePitchRad + cos(t * 0.65) * 0.025 else basePitchRad
        }
        val minUnclipped = minUnclippedDistanceFor(yaw, pitch)
        val minZoom = if (fitDistance > 0.0) {
            (minUnclipped / fitDistance).coerceIn(CartStick.MIN_ZOOM, CartStick.MAX_ZOOM)
        } else {
            CartStick.MIN_ZOOM
        }
        if (stick.attached) {
            stick.setMinZoom(minZoom)
        }
        val effectiveDistance = maxOf(fitDistance * stick.zoomScale, minUnclipped).coerceAtLeast(0.02)
        updateDistanceProjection(effectiveDistance)
        val eye = CartFraming.orbitEyeSpherical(
            floatArrayOf(centerX.toFloat(), centerY.toFloat(), centerZ.toFloat()),
            effectiveDistance,
            yaw,
            pitch,
        )
        camera?.lookAt(eye[0], eye[1], eye[2], centerX, centerY, centerZ, 0.0, 1.0, 0.0)
    }

    private fun setupEnvironment(engine: com.google.android.filament.Engine) {
        val scene = scene ?: return
        ibl = runCatching {
            val bundle = KTX1Loader.createIndirectLight(engine, readAsset("carts/ibl/ibl_ibl.ktx"))
            iblCubemap = bundle.cubemap
            bundle.indirectLight?.also { it.intensity = 16_000f }
        }.getOrNull()
        skybox = runCatching {
            val bundle = KTX1Loader.createSkybox(engine, readAsset("carts/ibl/ibl_skybox.ktx"))
            skyboxCubemap = bundle.cubemap
            bundle.skybox
        }.getOrNull()
        scene.indirectLight = ibl
        scene.skybox = if (studio) skybox else null

        sun = EntityManager.get().create()
        LightManager.Builder(LightManager.Type.DIRECTIONAL)
            .color(1.0f, 0.98f, 0.94f)
            .intensity(26_000f)
            .direction(-0.4f, -0.8f, -0.45f)
            .castShadows(false)
            .build(engine, sun)
        scene.addEntity(sun)

        fillLight = EntityManager.get().create()
        LightManager.Builder(LightManager.Type.DIRECTIONAL)
            .color(0.84f, 0.90f, 1.0f)
            .intensity(10_000f)
            .direction(0.55f, -0.35f, 0.65f)
            .castShadows(false)
            .build(engine, fillLight)
        scene.addEntity(fillLight)
    }

    private fun readAsset(path: String): ByteBuffer {
        val bytes = context.assets.open(path).use { it.readBytes() }
        return ByteBuffer.allocateDirect(bytes.size).order(ByteOrder.nativeOrder()).apply {
            put(bytes)
            rewind()
        }
    }

    private fun stopLoop() {
        running = false
        Choreographer.getInstance().removeFrameCallback(this)
    }

    private fun destroyFilament() {
        pendingConsole = null
        val owner = engineOwner
        val engine = owner?.engine
        if (owner != null && engine != null && CartsEngine.isRunning() && CartsEngine.currentEngineId() == engineId) {
            if (shown != null && shownIsMedia && lookTextures.isNotEmpty()) {
                runCatching { CartMaterials.resetLabels(engine, shown!!.entities) }
            }
            shown?.let { scene?.removeEntities(it.entities) }
            shown = null
            shownIsMedia = false
            if (sun != 0) runCatching { scene?.remove(sun) }
            if (fillLight != 0) runCatching { scene?.remove(fillLight) }
            runCatching { scene?.indirectLight = null }
            runCatching { scene?.skybox = null }
            // Drain any in-flight GPU work on FEngine::loop before destroying textures, IBL/skybox cubemaps, or swapchain.
            runCatching { engine.flushAndWait() }
            runCatching { swapChain?.let { engine.destroySwapChain(it) } }
            runCatching { renderer?.let { engine.destroyRenderer(it) } }
            runCatching { view?.let { engine.destroyView(it) } }
            runCatching { camera?.let { engine.destroyCameraComponent(it.entity); EntityManager.get().destroy(it.entity) } }
            runCatching { ibl?.let { engine.destroyIndirectLight(it) } }
            runCatching { skybox?.let { engine.destroySkybox(it) } }
            runCatching { iblCubemap?.let { engine.destroyTexture(it) } }
            runCatching { skyboxCubemap?.let { engine.destroyTexture(it) } }
            lookTextures.forEach { runCatching { engine.destroyTexture(it) } }
            if (sun != 0) runCatching { engine.destroyEntity(sun); EntityManager.get().destroy(sun) }
            if (fillLight != 0) runCatching { engine.destroyEntity(fillLight); EntityManager.get().destroy(fillLight) }
            runCatching { scene?.let { engine.destroyScene(it) } }
            scene = null
        }
        dropReferences()
    }

    private fun dropReferences() {
        engineOwner = null
        engineId = 0L
        shown = null
        shownIsMedia = false
        pendingConsole = null
        lookTextures.clear()
        scene = null
        swapChain = null
        renderer = null
        view = null
        camera = null
        ibl = null
        skybox = null
        iblCubemap = null
        skyboxCubemap = null
        sun = 0
        fillLight = 0
    }
}
