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
        VULKAN -> "Vulkan draws PS1 primitives on the GPU. The canonical 1x VRAM stays byte-exact; higher internal resolutions are sharper. Falls back to Software if unavailable. Run-Ahead uses Software."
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
}
