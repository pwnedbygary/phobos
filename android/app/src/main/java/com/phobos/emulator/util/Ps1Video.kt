package com.phobos.emulator.util

/**
 * The PlayStation's "Renderer" setting: "Software" (the default, exact reference) or "Vulkan"
 * (the byte-exact 1x base renderer with optional internal upscaling, falling back to Software if
 * Vulkan can't start or stops). Persisted as a string and handed to the PS1 core; the provider
 * may override it at load with debug.phobos.ps1.renderer.
 */
object Ps1Renderer {
    const val SOFTWARE = "Software"
    const val VULKAN = "Vulkan"

    val choices = listOf(SOFTWARE, VULKAN)

    fun normalize(renderer: String?): String =
        if (renderer == VULKAN || renderer == "vulkan") VULKAN else SOFTWARE

    fun label(renderer: String): String = when (normalize(renderer)) {
        VULKAN -> "Vulkan"
        else -> "Software (exact)"
    }

    fun description(renderer: String): String = when (normalize(renderer)) {
        VULKAN -> "Vulkan draws PS1 primitives on the GPU and renders 3D geometry at higher internal resolutions (1x-4x) with a filtered resolve; canonical 1x VRAM stays byte-exact. Falls back to Software if unavailable. Run-Ahead uses 1x Software."
        else -> "Software draws every pixel as the PS1 does, the exact reference."
    }
}

/**
 * The PlayStation Vulkan renderer's internal resolution: 1x (Native, exact) through 4x. Only the
 * Vulkan renderer uses it; Software always renders at 1x. The core clamps to 1x-4x and to the
 * GPU's limits.
 */
object Ps1InternalResolution {
    const val MIN = 1
    const val MAX = 4
    const val DEFAULT = 1

    val choices = (MIN..MAX).toList()

    fun clamp(scale: Int): Int = scale.coerceIn(MIN, MAX)

    fun label(scale: Int): String = when (clamp(scale)) {
        1 -> "1x (Native)"
        else -> "${clamp(scale)}x"
    }

    fun description(renderer: String, live: Boolean = false): String =
        if (Ps1Renderer.normalize(renderer) == Ps1Renderer.VULKAN) {
            "How many times over Vulkan renders PS1 3D geometry. 1x (Native) is exact; higher is smoother and sharper." +
                (if (live) " Applies live;" else "") +
                " Canonical 1x VRAM and save states stay exact. Run-Ahead uses 1x Software."
        } else {
            "Vulkan renderer only. Software and Run-Ahead always render at 1x (Native)."
        }
}

/**
 * The PlayStation Vulkan renderer's optional display-space texture filtering. Nearest (Exact) is
 * the default and byte-exact canonical path; Bilinear and Bilinear (3D Only) smooth textured
 * primitives at display time while canonical 1x VRAM and save states stay exact. Persisted as a
 * string and handed to the PS1 core; the provider may override at load with
 * debug.phobos.ps1.texture_filter.
 */
object Ps1TextureFilter {
    const val NEAREST = "Nearest"
    const val BILINEAR = "Bilinear"
    const val BILINEAR_3D = "Bilinear (3D Only)"

    val choices = listOf(NEAREST, BILINEAR, BILINEAR_3D)

    fun normalize(filter: String?): String = when (filter) {
        BILINEAR, "bilinear", "1" -> BILINEAR
        BILINEAR_3D, "bilinear3d", "2" -> BILINEAR_3D
        else -> NEAREST
    }

    fun coreValue(filter: String): Int = when (normalize(filter)) {
        BILINEAR -> 1
        BILINEAR_3D -> 2
        else -> 0
    }

    fun label(filter: String): String = when (normalize(filter)) {
        BILINEAR -> BILINEAR
        BILINEAR_3D -> BILINEAR_3D
        else -> "Nearest (Exact)"
    }

    fun description(renderer: String, live: Boolean = false): String =
        if (Ps1Renderer.normalize(renderer) == Ps1Renderer.VULKAN) {
            "Smooths PS1 textures with CLUT-aware bilinear filtering in Vulkan; Bilinear (3D Only) leaves " +
                "sprites and rectangles pixel-exact. Canonical 1x VRAM and save states stay exact." +
                (if (live) " Applies live;" else " Applies when a game starts.") +
                " Nearest (Exact) is the default."
        } else {
            "Vulkan renderer only. Software and Run-Ahead always render exact Nearest at 1x."
        }
}

/**
 * The PlayStation Vulkan renderer's anisotropic filtering cap for Bilinear texture filtering:
 * Off (default) or 2x/4x/8x/16x. Enabled only when Renderer is Vulkan and Texture Filtering is
 * not Nearest; the persisted choice survives toggling back to Nearest (effective() reports Off
 * while Nearest is active).
 */
object Ps1Anisotropy {
    const val OFF = 0

    val choices = listOf(0, 2, 4, 8, 16)

    fun normalize(aniso: Int): Int = when (aniso) {
        2, 4, 8, 16 -> aniso
        else -> OFF
    }

    fun label(aniso: Int): String = when (normalize(aniso)) {
        OFF -> "Off"
        else -> "${normalize(aniso)}x"
    }

    fun enabled(renderer: String, filter: String): Boolean =
        Ps1Renderer.normalize(renderer) == Ps1Renderer.VULKAN &&
            Ps1TextureFilter.normalize(filter) != Ps1TextureFilter.NEAREST

    /** The core's effective cap: Off while Texture Filtering is Nearest, else the normalized choice. */
    fun effective(filter: String, aniso: Int): Int =
        if (Ps1TextureFilter.normalize(filter) == Ps1TextureFilter.NEAREST) OFF else normalize(aniso)

    fun description(renderer: String, filter: String, live: Boolean = false): String = when {
        Ps1Renderer.normalize(renderer) != Ps1Renderer.VULKAN ->
            "Vulkan renderer only. Software and Run-Ahead always render exact Nearest at 1x."
        Ps1TextureFilter.normalize(filter) == Ps1TextureFilter.NEAREST ->
            "Choose Bilinear or Bilinear (3D Only) to enable anisotropic filtering."
        else ->
            "Sharpens oblique and distant textures by sampling along the view angle; higher caps keep more " +
                "detail at the same GPU cost per tap. Canonical 1x VRAM and save states stay exact." +
                (if (live) " Applies live." else " Applies when a game starts.")
    }
}

/** How a loaded PlayStation surface is presented: by the CPU (Software or Run-Ahead) or by Vulkan's swapchain. */
enum class Ps1Presentation { NONE, CPU, VULKAN }

/** Pure PS1 presentation-mode and Surface-recreation epoch logic (tested on the JVM). */
object Ps1Surface {
    const val SYSTEM_NAME = "PlayStation"

    /** The presentation API a session needs for [renderer] and [runAhead], or NONE for unrelated systems. */
    fun clampRunAhead(frames: Int): Int = frames.coerceIn(0, 2)

    fun presentation(loaded: Boolean, systemName: String, renderer: String, runAhead: Int): Ps1Presentation = when {
        !loaded || systemName != SYSTEM_NAME -> Ps1Presentation.NONE
        Ps1Renderer.normalize(renderer) != Ps1Renderer.VULKAN -> Ps1Presentation.CPU
        clampRunAhead(runAhead) > 0 -> Ps1Presentation.CPU
        else -> Ps1Presentation.VULKAN
    }

    /** Whether a PlayStation presentation transition needs a brand-new SurfaceView (and native Surface). */
    fun needsNewSurface(previous: Ps1Presentation, next: Ps1Presentation): Boolean =
        previous != Ps1Presentation.NONE && next != Ps1Presentation.NONE && previous != next
}

/**
 * Tracks the PS1 surface epoch: increments once whenever a loaded PlayStation game moves between
 * CPU-presented and Vulkan-presented modes (live Software <-> Vulkan, Run-Ahead 0 <-> >0 while
 * Vulkan is selected, or loading a PS1 game whose surface API differs from the last PS1 one).
 * Unrelated systems and settings never change it.
 */
class Ps1SurfaceEpochTracker {
    private var last: Ps1Presentation = Ps1Presentation.NONE
    var epoch: Int = 0
        private set

    /** Returns true when [epoch] incremented on this update. */
    fun update(loaded: Boolean, systemName: String, renderer: String, runAhead: Int): Boolean {
        if (!loaded || systemName != Ps1Surface.SYSTEM_NAME) return false
        val next = Ps1Surface.presentation(true, systemName, renderer, runAhead)
        if (next == Ps1Presentation.NONE) return false
        val changed = Ps1Surface.needsNewSurface(last, next)
        if (changed) epoch++
        last = next
        return changed
    }
}

/**
 * Thread-safe controller for the PS1 surface epoch. Keeps the latest requested
 * (renderer, Run-Ahead) pair under one lock, so rapid back-to-back toggles on
 * Dispatchers.IO never read a stale peer value from the DataStore-backed settings flow,
 * and serializes the native setter ahead of the epoch update.
 */
class Ps1SurfaceEpochController(
    private val onEpochChanged: (Int) -> Unit = {},
) {
    private val lock = Any()
    private val tracker = Ps1SurfaceEpochTracker()
    private var loaded = false
    private var systemName = ""
    private var requestedRenderer = Ps1Renderer.SOFTWARE
    private var requestedRunAhead = 0

    var epoch: Int = 0
        private set

    private fun applyLocked() {
        if (tracker.update(loaded, systemName, requestedRenderer, requestedRunAhead)) {
            epoch = tracker.epoch
            onEpochChanged(epoch)
        }
    }

    /** Initializes/syncs the requested persisted values without changing the loaded session. */
    fun syncRequested(renderer: String, runAhead: Int) {
        synchronized(lock) {
            requestedRenderer = Ps1Renderer.normalize(renderer)
            requestedRunAhead = Ps1Surface.clampRunAhead(runAhead)
        }
    }

    /** Marks the current session loaded/unloaded; a loaded PS1 game applies the requested API. */
    fun setLoaded(loaded: Boolean, systemName: String) {
        synchronized(lock) {
            this.loaded = loaded
            this.systemName = if (loaded) systemName else ""
            if (loaded) applyLocked()
        }
    }

    /**
     * Applies a live renderer change atomically with the epoch update. [beforeEpoch] is the native
     * setter and runs under the same lock before the tracker/epoch recomputation.
     */
    fun updateRenderer(renderer: String, beforeEpoch: (String) -> Unit = {}): Int {
        synchronized(lock) {
            val normalized = Ps1Renderer.normalize(renderer)
            requestedRenderer = normalized
            beforeEpoch(normalized)
            applyLocked()
            return epoch
        }
    }

    /**
     * Applies a live Run-Ahead change atomically with the epoch update, using the latest requested
     * renderer (not the asynchronously persisted settings flow).
     */
    fun updateRunAhead(frames: Int, beforeEpoch: (Int) -> Unit = {}): Int {
        synchronized(lock) {
            val clamped = Ps1Surface.clampRunAhead(frames)
            requestedRunAhead = clamped
            beforeEpoch(clamped)
            applyLocked()
            return epoch
        }
    }

    val currentRenderer: String get() = synchronized(lock) { requestedRenderer }
    val currentRunAhead: Int get() = synchronized(lock) { requestedRunAhead }
}
