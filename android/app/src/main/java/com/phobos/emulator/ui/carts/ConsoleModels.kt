package com.phobos.emulator.ui.carts

/**
 * Hardware category for each platform on Cartouche's main stage.
 */
enum class PlatformCategory(val label: String) {
    CONSOLE("Console"),
    HANDHELD("Handheld"),
    ARCADE("Arcade"),
    COMPUTER("Computer"),
}

/**
 * How the Cartouche launcher stage presents a Phobos platform: its 3D console/handheld GLB under
 * `assets/carts/consoles/<modelId>.glb` (when available), its category badge, and its resting camera pose
 * matching Cartouche's shelf/handheld framing. Platforms with `modelId == null` are awaiting artist-made
 * watertight console models and fall back cleanly to their 3D cartridge/disc/PCB on the studio stage.
 */
data class ConsoleSpec(
    val system: String,
    val modelId: String?,
    val category: PlatformCategory,
    val yawDeg: Float,
    val pitchDeg: Float,
    val zoom: Float = 1.0f,
    val credit: String? = null,
)

object ConsoleModels {

    private val specs: Map<String, ConsoleSpec> = listOf(
        // Authentic Cartouche platforms (7 CC-BY-4.0 GLBs + 4 Godot-exported watertight consoles)
        ConsoleSpec("Famicom", "nes", PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("Super Famicom", "snes", PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("Nintendo 64", "n64", PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("Game Boy", "gb", PlatformCategory.HANDHELD, yawDeg = 8f, pitchDeg = 12f),
        ConsoleSpec("Game Boy Color", "gbc", PlatformCategory.HANDHELD, yawDeg = 8f, pitchDeg = 12f),
        ConsoleSpec("Game Boy Advance", "gba_sp", PlatformCategory.HANDHELD, yawDeg = 8f, pitchDeg = 12f),
        ConsoleSpec("Master System", "mastersystem", PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("Mega Drive", "megadrive", PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("PlayStation", "psx", PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("PlayStation Portable", "psp", PlatformCategory.HANDHELD, yawDeg = 8f, pitchDeg = 12f),

        // Remaining Phobos platforms (clean physical media fallback until artist-made console GLBs are added)
        ConsoleSpec("Super Game Boy", null, PlatformCategory.CONSOLE, yawDeg = 18f, pitchDeg = 12f),
        ConsoleSpec("SG-1000", null, PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("Mega 32X", null, PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("Game Gear", "gamegear", PlatformCategory.HANDHELD, yawDeg = 8f, pitchDeg = 12f),
        ConsoleSpec("Mega CD", null, PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("Mega CD 32X", null, PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("Neo Geo", null, PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("Neo Geo CD", null, PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("Neo Geo Pocket", null, PlatformCategory.HANDHELD, yawDeg = 8f, pitchDeg = 12f),
        ConsoleSpec("Neo Geo Pocket Color", null, PlatformCategory.HANDHELD, yawDeg = 8f, pitchDeg = 12f),
        ConsoleSpec("PC Engine", null, PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("PC Engine CD", null, PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("SuperGrafx", null, PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("WonderSwan", null, PlatformCategory.HANDHELD, yawDeg = 8f, pitchDeg = 12f),
        ConsoleSpec("WonderSwan Color", null, PlatformCategory.HANDHELD, yawDeg = 8f, pitchDeg = 12f),
        ConsoleSpec("Pocket Challenge V2", null, PlatformCategory.HANDHELD, yawDeg = 8f, pitchDeg = 12f),
        ConsoleSpec("Atari 2600", "atari2600", PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("ColecoVision", null, PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("MSX", null, PlatformCategory.COMPUTER, yawDeg = 18f, pitchDeg = 24f),
        ConsoleSpec("MSX2", null, PlatformCategory.COMPUTER, yawDeg = 18f, pitchDeg = 24f),
        ConsoleSpec("ZX Spectrum", null, PlatformCategory.COMPUTER, yawDeg = 18f, pitchDeg = 24f),
        ConsoleSpec("ZX Spectrum 128", null, PlatformCategory.COMPUTER, yawDeg = 18f, pitchDeg = 24f),
        ConsoleSpec("Mega LD", null, PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("PC Engine LD", null, PlatformCategory.CONSOLE, yawDeg = 20f, pitchDeg = 22f),
        ConsoleSpec("Arcade", null, PlatformCategory.ARCADE, yawDeg = 18f, pitchDeg = 10f),
    ).associateBy { it.system }

    fun specFor(system: String): ConsoleSpec? = specs[system]

    fun hasConsoleModel(system: String): Boolean = specs[system]?.modelId != null

    internal fun allSpecs(): List<ConsoleSpec> = specs.values.toList()
}
