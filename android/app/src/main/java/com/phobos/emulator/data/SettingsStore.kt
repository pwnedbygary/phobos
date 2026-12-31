package com.phobos.emulator.data

import android.content.Context
import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.*
import androidx.datastore.preferences.preferencesDataStore
import com.phobos.emulator.LogLevel
import com.phobos.emulator.input.ControlOverrides
import com.phobos.emulator.input.DEFAULT_HOTKEYS
import com.phobos.emulator.input.HotkeyAction
import com.phobos.emulator.input.HotkeyBindings
import com.phobos.emulator.input.PspRightStick
import com.phobos.emulator.input.ScopedKeys
import com.phobos.emulator.input.showScreensaverDefault
import com.phobos.emulator.ui.hud.HudConfig
import com.phobos.emulator.ui.theme.ThemeRegistry
import com.phobos.emulator.ui.touch.AnalogMode
import com.phobos.emulator.ui.touch.DpadMode
import com.phobos.emulator.ui.touch.HapticLevel
import com.phobos.emulator.ui.touch.TouchPrefs
import com.phobos.emulator.util.Ps1Anisotropy
import com.phobos.emulator.util.Ps1ControllerFeel
import com.phobos.emulator.util.Ps1InternalResolution
import com.phobos.emulator.util.Ps1Renderer
import com.phobos.emulator.util.Ps1TextureFilter
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.map

private val Context.dataStore: DataStore<Preferences> by preferencesDataStore(name = "settings")

/** Parses a persisted enum name, falling back to [default] for unknown or renamed values. */
private inline fun <reified T : Enum<T>> enumOrDefault(name: String, default: T): T =
    enumValues<T>().firstOrNull { it.name == name } ?: default

/** How strongly cards and the backdrop take the glass look. */
enum class GlassEffects(val label: String, val description: String) {
    FULL("Full", "See-through cards over soft color glows, with gloss and shading"),
    SUBTLE("Subtle", "Calmer: faint glows and mostly solid cards"),
    OFF("Off", "Solid cards and dock, with no glows, gloss or shading"),
}

/** A style layered over the chosen theme's colors, modifying the Cartouche launcher's backdrop, panels, type and shapes. */
enum class UiEffects(val label: String, val description: String) {
    NONE("None", "Clean theme on its own, with subtle console lighting and glass effects"),
    RETROWAVE("Retrowave", "Synthwave sunset backdrop, neon glow on titles, prompts and panels. Best with Synthwave '84"),
    PIXEL_ART("Pixel art", "Pixel fonts, stepped corners, solid pixel panels and an animated pixel backdrop"),
    XMB("XMB waves", "Glass panels over slowly flowing waves of light on a color gradient"),
}

/** The scene the Pixel art style draws behind the pages (Settings → Appearance → Backdrop). */
enum class PixelBackdropScene(val label: String, val description: String) {
    SAKURA_CYCLE("Sakura", "A day and a night every eight minutes: the sun sets, the stars come out and the moon rises, while petals fall"),
    SAKURA_DAY("Sakura day", "Cherry blossom petals falling under a bright sun"),
    SAKURA_NIGHT("Sakura night", "Cherry blossom petals falling under a full moon"),
    PLAINS("Pixel plains", "A Mario-like stage: heroes run and jump, collect coins and stomp foes"),
    NIGHT_DRIVE("Night drive", "A road racing toward a striped sun between the mountains"),
}

/**
 * Pixel art scenes since removed, each read as the kept one closest to it: Space and Pixel castle, starry
 * nights, as Sakura night; Underwater, bright and blue, as Sakura day.
 */
private val removedPixelScenes = mapOf(
    "SPACE" to PixelBackdropScene.SAKURA_NIGHT,
    "CASTLE" to PixelBackdropScene.SAKURA_NIGHT,
    "UNDERWATER" to PixelBackdropScene.SAKURA_DAY,
)

/** The Pixel art scene stored as [name]. Pre-split installs stored SAKURA for the moonlit scene. */
private fun pixelBackdropNamed(name: String): PixelBackdropScene =
    removedPixelScenes[name] ?: if (name == "SAKURA") PixelBackdropScene.SAKURA_NIGHT else enumOrDefault(name, PixelBackdropScene.SAKURA_CYCLE)

/** The Manga ink scene stored as [name]: Splash page, since redrawn as the magazine cover, reads as the cover. */
private fun mangaBackdropNamed(name: String): MangaBackdropScene =
    if (name == "SPLASH") MangaBackdropScene.COVER else enumOrDefault(name, MangaBackdropScene.TONE)

/** The screensaver's backdrop stored as [name]: a removed Pixel art scene's entry reads as its scene does, Splash page's as the cover. */
private fun screensaverBackdropNamed(name: String): CatalogBackdrop {
    if (name == "MANGA_SPLASH") return CatalogBackdrop.MANGA_COVER
    val removed = if (name.startsWith("PIXEL_")) removedPixelScenes[name.removePrefix("PIXEL_")] else null
    return removed?.toCatalog() ?: enumOrDefault(name, CatalogBackdrop.MATCH_APP)
}

/** How the Library draws its consoles (Settings → Dioramas & Carts). */
enum class PlatformIconPack(val label: String, val description: String) {
    SYSTEMATIC("Systematic", "BAXY Square's top-down consoles (MIT) in their original colors, regardless of theme"),
    MATCH_STYLE("Match style", "The consoles in the style's own look: glass, neon, pixel art, 16-bit, glossy, ink or phosphor"),
}

/** Manga ink backdrop variants. */
enum class MangaBackdropScene(val label: String, val description: String) {
    TONE("Screentone", "A halftone screentone rising from the bottom, with scratched highlights"),
    SPEED_LINES("Speed lines", "Focus lines converging on a clear space in the middle"),
    COVER("Magazine cover", "Weekly Shonen Phobos announces the new series: ares, now on Android, and back to Windows and Linux"),
    TRUCK("Truck-kun", "The isekai truck charges out of focus lines, headlights blazing"),
}

/** 16-bit RPG backdrop variants. */
enum class RpgBackdropScene(val label: String, val description: String) {
    LATTICE("Lattice", "A faint diamond lattice behind the menu windows"),
    STARS("Starfield", "Twinkling stars over a deep menu sky"),
    DUNGEON("Dungeon", "Brick courses with torchlight pools"),
}

/** Retrowave / synthwave backdrop variants. */
enum class RetrowaveBackdropScene(val label: String, val description: String) {
    SUNSET("Sunset", "Banded sun over a perspective grid floor"),
    GRID("Neon grid", "An endless neon floor grid without the sun"),
    CITY("Night city", "A dense skyline of neon-lit towers glowing over the water"),
}

/** CRT terminal backdrop phosphor tint. */
enum class CrtBackdropScene(val label: String, val description: String) {
    GREEN("Green phosphor", "A green-glowing tube: scanlines, curved corners, a rolling refresh band and burned-in boot text"),
    AMBER("Amber phosphor", "A warm amber tube: scanlines, curved corners, a rolling refresh band and burned-in boot text"),
    BLUE("Blue phosphor", "A cool blue tube: scanlines, curved corners, a rolling refresh band and burned-in boot text"),
}

/** Glass / default backdrop variants when no solid style owns the scene. */
enum class GlassBackdropScene(val label: String, val description: String) {
    GLOWS("Soft glows", "Floating color orbs behind the glass cards"),
    AURORA("Aurora", "Slow vertical color bands like an aurora"),
    MESH("Mesh", "A faint geometric mesh over the background"),
}

/** XMB wave backdrop variants. */
enum class XmbBackdropScene(val label: String, val description: String) {
    WAVES("Waves", "Slow ribbons of light over a color gradient"),
    CALM("Calm", "One faint ribbon drifting over the gradient"),
    DEEP("Deep", "Sheets of fine strands turning over a darker depth, with sparkles drifting up"),
}

/** How XMB colors change over time (Settings → Appearance → XMB colors). */
enum class XmbToneMotion(val label: String, val description: String) {
    TRANSITIONING("Slowly transition", "Gradually shifts background and wave colors across your color scheme"),
    STATIC("Static", "Keeps background and wave colors fixed on your color scheme"),
}

/** Idle screensaver that shows only the current backdrop until interrupted. */
enum class ScreensaverDelay(val label: String, val description: String, val millis: Long?) {
    OFF("Off", "No screensaver", null),
    ONE_MINUTE("1 minute", "Show the backdrop after one minute idle", 60_000L),
    FIVE_MINUTES("5 minutes", "Show the backdrop after five minutes idle", 300_000L),
    TEN_MINUTES("10 minutes", "Show the backdrop after ten minutes idle", 600_000L),
}

enum class RegionPreference(val label: String) {
    NTSC_U_NTSC_J_PAL("NTSC-U -> NTSC-J -> PAL"),
    NTSC_U_PAL_NTSC_J("NTSC-U -> PAL -> NTSC-J"),
    NTSC_J_NTSC_U_PAL("NTSC-J -> NTSC-U -> PAL"),
    NTSC_J_PAL_NTSC_U("NTSC-J -> PAL -> NTSC-U"),
    PAL_NTSC_U_NTSC_J("PAL -> NTSC-U -> NTSC-J"),
    PAL_NTSC_J_NTSC_U("PAL -> NTSC-J -> NTSC-U")
}

enum class AspectRatioMode(val label: String) {
    STRETCHED("Stretched"),
    CORE_PROVIDED("Core Provided"),
    INTEGER_SCALED("Integer Scaled")
}

enum class GameTitleDisplay(val label: String, val description: String) {
    ENGLISH("English", "Show English titles; falls back to the filename when a disc title is in another script"),
    UNTRANSLATED("Untranslated", "Show the original disc or ROM title as stored in the game"),
    FILENAME("Filename", "Show the ROM filename without its file extension"),
}

enum class GameMediaDisplay(val label: String, val description: String) {
    CARTS_3D("3D Carts & Discs", "Interactive 3D cartridges and discs with real label scans"),
    BOXES_3D("3D Game Boxes", "Interactive 3D game cases and boxes wrapped in box artwork"),
    BOX_ART_2D("2D Box Artwork", "Flat 2D box art covers without 3D rendering"),
}

enum class DioramasPreset(val label: String, val consoleDioramas: Boolean, val gameMediaDisplay: GameMediaDisplay) {
    ALL_2D("All 2D", false, GameMediaDisplay.BOX_ART_2D),
    ICONS_AND_CARTS_3D("2D Icons + 3D Carts", false, GameMediaDisplay.CARTS_3D),
    DIORAMA_AND_2D_ART("Diorama + 2D Art", true, GameMediaDisplay.BOX_ART_2D),
    DIORAMA_AND_BOXES_3D("Diorama + 3D Boxes", true, GameMediaDisplay.BOXES_3D),
    FULL_3D("Full 3D", true, GameMediaDisplay.CARTS_3D);

    companion object {
        fun match(consoleDioramas: Boolean, gameMediaDisplay: GameMediaDisplay): DioramasPreset? =
            entries.firstOrNull { it.consoleDioramas == consoleDioramas && it.gameMediaDisplay == gameMediaDisplay }
    }
}

data class EmulatorSettings(
    val themeId: String = ThemeRegistry.DEFAULT_ID,
    val uiEffects: UiEffects = UiEffects.NONE,
    val pixelBackdrop: PixelBackdropScene = PixelBackdropScene.SAKURA_CYCLE,
    val mangaBackdrop: MangaBackdropScene = MangaBackdropScene.TONE,
    val rpgBackdrop: RpgBackdropScene = RpgBackdropScene.LATTICE,
    val retrowaveBackdrop: RetrowaveBackdropScene = RetrowaveBackdropScene.SUNSET,
    val crtBackdrop: CrtBackdropScene = CrtBackdropScene.GREEN,
    val glassBackdrop: GlassBackdropScene = GlassBackdropScene.GLOWS,
    val xmbBackdrop: XmbBackdropScene = XmbBackdropScene.WAVES,
    val xmbToneMotion: XmbToneMotion = XmbToneMotion.TRANSITIONING,
    val platformIconPack: PlatformIconPack = PlatformIconPack.SYSTEMATIC,
    val gameTitleDisplay: GameTitleDisplay = GameTitleDisplay.ENGLISH,
    val screensaverDelay: ScreensaverDelay = ScreensaverDelay.OFF,
    /** Independent of the app style: which catalog backdrop the idle screensaver shows. */
    val screensaverBackdrop: CatalogBackdrop = CatalogBackdrop.MATCH_APP,
    val glassEffects: GlassEffects = GlassEffects.FULL,
    val regionPreference: RegionPreference = RegionPreference.NTSC_U_NTSC_J_PAL,
    val fastBoot: Boolean = false,
    val muteAudio: Boolean = false,
    val colorEmulation: Boolean = true,
    val interframeBlending: Boolean = true,
    val overscan: Boolean = false,
    /** SNES, GBA and WonderSwan render dot-accurate instead of by scanline. Default ON (2026-12-23). */
    val pixelAccuracy: Boolean = true,
    /** Keep high-refresh modes (e.g. 120 Hz for 60 Hz games) for a shorter compositor period. Default ON. */
    val lowLatencyHighRefresh: Boolean = true,
    val runAhead: Boolean = false,
    val autoSaveState: Boolean = true,
    val autoLoadState: Boolean = false,
    val fullScreenMode: Boolean = false,
    // The intro as the app opens to the Library (IntroSplash).
    val introAnimation: Boolean = true,
    val showTouchControls: Boolean = true,
    val touch: TouchPrefs = TouchPrefs(),
    // "<familyKey>_<land|port>" -> TouchLayoutCodec-encoded per-element overrides.
    val touchLayouts: Map<String, String> = emptyMap(),
    val showPerformanceMonitor: Boolean = false,
    val perfShowFps: Boolean = true,
    val perfShowFrameTime: Boolean = true,
    val perfShowRam: Boolean = true,
    val perfShowCore: Boolean = true,
    val perfShowShaderFails: Boolean = false,
    val perfShowGraph: Boolean = true,
    val perfShowCpu: Boolean = true,
    val perfShowGpu: Boolean = true,
    val perfShowBattery: Boolean = false,
    val perfShowThermal: Boolean = false,
    val perfShowSystem: Boolean = false,
    val perfShowClock: Boolean = false,
    val perfHudHorizontal: Boolean = false,
    /** The HUD items' order as their names ("FPS,GRAPH,…"); empty for the default (HudItem.parseOrder). */
    val perfHudOrder: String = "",
    val perfHudOpacity: Float = 0.55f,
    val perfOverlayScale: Float = 1.0f,
    val perfOverlayPosX: Float = 1.0f,  // 0=left, 1=right
    val perfOverlayPosY: Float = 0.0f,  // 0=top, 1=bottom
    /** The monitor's Position (a HudPosition name); empty until set, when the dragged position above decides it. */
    val perfHudPosition: String = "",
    /** Where the monitor was moved on screen in each orientation ("x,y"); empty for the position above. */
    val perfHudPosLandscape: String = "",
    val perfHudPosPortrait: String = "",
    /** The monitor's size set on screen in each orientation ("w,h" of the screen); empty for its automatic size. */
    val perfHudSizeLandscape: String = "",
    val perfHudSizePortrait: String = "",
    val zxKeyboardOpacity: Float = 1.0f,  // on-screen ZX Spectrum and MSX keyboard alpha (0-1)
    val zxTapeMuted: Boolean = true,     // mute the loud ZX tape-loading screech (default ON — only silences the tape stream, not game audio)
    val logVerbosity: LogLevel = LogLevel.INFO,
    val fastForwardSpeed: Float = 2.0f,
    val n64Upscale: Int = 1,
    val n64Recompiler: Boolean = true,
    val ps1Recompiler: Boolean = true,
    /** PlayStation Run-Ahead: 0 off, 1 or 2 look-ahead frames. Default off. */
    val ps1RunAhead: Int = 0,
    /** PlayStation renderer: "Software" (default, exact) or "Vulkan" (byte-exact 1x base + internal res). */
    val ps1Renderer: String = Ps1Renderer.SOFTWARE,
    /** PlayStation Vulkan internal resolution: 1 (Native, default) through 4. */
    val ps1InternalResolution: Int = Ps1InternalResolution.DEFAULT,
    /** PlayStation optional Vulkan texture filtering: Nearest (Exact, default), Bilinear, Bilinear (3D Only). */
    val ps1TextureFilter: String = Ps1TextureFilter.NEAREST,
    /** PlayStation anisotropic cap for Bilinear: Off (default) or 2x/4x/8x/16x; persisted across toggles. */
    val ps1Anisotropy: Int = Ps1Anisotropy.OFF,
    val skipBootRom: Boolean = false,
    val customDriverPath: String = "",
    val driverUpdateNotifications: Boolean = true,
    val driverUpdateCheckTime: Long = 0L,
    /** Check GitHub for a newer Phobos at most once a day when it starts. */
    val appUpdateAutoCheck: Boolean = true,
    /** Offer the nightly build of every push to master, not only releases. */
    val appUpdateNightly: Boolean = false,
    val appUpdateCheckTime: Long = 0L,
    /** Download games' box art from libretro's thumbnail server, after each folder scan and for the Library's rows. */
    val artDownload: Boolean = true,
    /** With the box art, each game's screenshot and title logo, kept for later: nothing shows them yet. */
    val artExtras: Boolean = true,
    /** Show interactive 3D consoles on the Home screen; off shows 2D platform icons instead. */
    val consoleDioramas: Boolean = true,
    /** Show carts (or discs) in a system's list, and the Library's cards as their carts. */
    val carts: Boolean = true,
    /** How games are displayed in Cartridge views: 3D carts/discs, 3D game boxes, or flat 2D box art. */
    val gameMediaDisplay: GameMediaDisplay = GameMediaDisplay.CARTS_3D,
    /** With carts, download their real label scans from the LaunchBox Games Database. */
    val realLabels: Boolean = true,
    /** Special-edition shells (gold Zelda, the Pokemon colours) unless switched off. */
    val cartsSpecialEditions: Boolean = true,
    /** Wear (scuffs, yellowing, worn labels) that grows with play time unless switched off. */
    val cartsWear: Boolean = true,
    /** GBA engraving: "none", "badge" or "lines" (the Cartridge wordmark stays dropped). */
    val cartsEngraving: String = "badge",
    /** Stored cart looks as JSON: "s:<system>"/"g:<id>" -> "finish|#rrggbb" (see CartLooks). */
    val cartsLooks: String = "",
    val ps1AnalogMode: Boolean = true,
    /** DualShock analog sensitivity (100..150%, default 133% = DuckStation's 1.33x). */
    val ps1AnalogSensitivity: Int = Ps1ControllerFeel.DEFAULT_SENSITIVITY,
    /** DualShock per-axis deadzone (0..30%, default 0%). */
    val ps1AnalogDeadzone: Int = Ps1ControllerFeel.DEFAULT_DEADZONE,
    /** Left stick acts as the D-pad while the DualShock is in Digital mode (default on). */
    val ps1AnalogInDigitalMode: Boolean = Ps1ControllerFeel.DEFAULT_ANALOG_IN_DIGITAL,
    val n64ExpansionPak: Boolean = true,
    val n64DisableVIProcessing: Boolean = false,
    val n64WeaveDeinterlacing: Boolean = false,
    val n64SupersampleScanout: Boolean = false,
    val n64ViOverclock: Int = 100,
    val n64UseDefaultCountPerOp: Boolean = true,
    val n64CountPerOp: Int = 2,
    val n64UseDefaultCpuOverclock: Boolean = true,
    val n64CpuOverclock: Int = 0,
    // Asynchronous RDP (Mupen64Plus "SynchronousRDP" off): faster, less accurate. Off by default.
    val n64AsyncRdp: Boolean = false,
    // Clamp RDP Scissor to VI: caps oversized RDP scissor heights at the VI's active scanout
    // height. Off by default for hardware accuracy; fixes ROM hacks that overflow Z/color
    // buffers (e.g. F-Zero ZX Overdrive). Applies immediately.
    val n64ClampScissorToVi: Boolean = false,
    // Opt-in speed hacks (Mupen-style approximations). Off by default; can break games.
    val n64FasterSync: Boolean = false,
    val n64SkipCaches: Boolean = false,
    val n64RspTaskMode: Boolean = false,
    val n64RspOverclock: Int = 1,
    val pinFastestCore: Boolean = true,
    /** How much faster than real time Neo Geo CD games run while the drive loads; 1 = real time. */
    val ngcdLoadSpeed: Int = 1,
    /** How much faster than real time ZX Spectrum games run while a tape plays; 1 = real time. */
    val zxLoadSpeed: Int = 1,
    /** How much faster than real time MSX games run while the cassette motor runs the tape; 1 = real time. */
    val msxLoadSpeed: Int = 1,
    /** The ZX Spectrum tape plays while a loader reads it and stops once the game moves on. */
    val zxTapeAuto: Boolean = true,
    val busyWaitPacing: Boolean = false,
    val n64Pak: String = "None",
    val n64DebugLogging: Boolean = false,
    val orientationVertical: Boolean = false,
    val firmwarePath: String = "",
    val savesPath: String = "",
    val statesPath: String = "",
    val screenshotsPath: String = "",
    val vulkanCachePath: String = "",
    /** The PSP's memory stick folder; empty for the shared one in the saves folder. */
    val pspMemoryStickPath: String = "",
    /** How many threads draw a PSP game's pictures (util/PspVideo.kt); 0, Auto, for all the device's cores but one. */
    val pspDrawingThreads: Int = 0,
    /** Who draws a PSP game's pictures (util/PspVideo.kt's PspRenderer): 0 Software, 1 Vulkan (the core's fast mode), 2 a legacy saved choice, taken as Vulkan. */
    val pspRenderer: Int = 0,
    /** The Vulkan renderer's internal resolution (util/PspVideo.kt): 1, Native, to 10 times the PSP's. */
    val pspResolution: Int = 1,
    /** Whether a PSP game's pictures are drawn alongside its own work (util/PspVideo.kt's PspGraphicsOverlap): 0 Off, 1 On. */
    val pspGraphicsOverlap: Int = 0,
    /** With it On, on a phone whose cores aren't alike: its drawing thread on the fastest core, the game's on the next. */
    val pspThreadPlacement: Boolean = false,
    /** The GE takes the time a real PSP's took over the same work (the core's "GE Timing" "PSP", the default), not
     *  Sony's peak rates ("Fast"). */
    val pspGeTiming: Boolean = true,
    /** File requests take no device time (the core's "File I/O" "Fast", experimental): loads, saves and installs at
     *  the host's speed, not a PSP's disc's and memory stick's. Off (the default): as a real PSP's devices take. */
    val pspFastFileIo: Boolean = false,
    /** What a controller's right stick does in a PSP game. */
    val pspRightStick: PspRightStick = PspRightStick.OFF,
    val arcadeRomsPath: String = "",
    val shaderPath: String = "",
    val aspectRatioMode: AspectRatioMode = AspectRatioMode.CORE_PROVIDED,
    // Map<AresBit, StringBinding> where StringBinding is "k:KEYCODE" or "a:AXIS:POS(1/0)"
    val inputMappings: Map<Int, String> = emptyMap(),
    /** Button bindings and hotkeys a console or a game changes from [inputMappings] and [hotkeys]. */
    val controlOverrides: ControlOverrides = ControlOverrides(),
    val hiddenSystems: Set<String> = emptySet(),
    val hotkeys: Map<String, List<List<Int>>> = emptyMap(),
    /** The controllers (InputDevice descriptors) seen sending Back, the key the default hotkeys start with. */
    val backSeenPads: Set<String> = emptySet(),
    val systemRomPaths: Map<String, Set<String>> = emptyMap(),
    val systemFirmwarePaths: Map<String, String> = emptyMap(),
    // ZX control scheme ids (ZX_SCHEMES) by "system/game", or by system for the games without their own
    val zxControlScheme: Map<String, Int> = emptyMap(),
    // ZX per-core key rebinds: system -> {keyboardLabel -> gamepadBit}
    val zxKeyBindings: Map<String, Map<String, Int>> = emptyMap(),
    val zxStickToKeys: Map<String, Boolean> = emptyMap(),
    val zxReversePitch: Map<String, Boolean> = emptyMap(),
    // The disc each multi-disc game last ran from: "<system>/<game>" -> disc index
    val lastDisc: Map<String, Int> = emptyMap(),
    val hasDefaultsInitialized: Boolean = false
)

class SettingsStore(private val dataStore: DataStore<Preferences>) {
    constructor(context: Context) : this(context.dataStore)

    companion object {
        val UI_THEME = stringPreferencesKey("ui_theme")
        // Read only when UI_EFFECTS was never written (settings from before the style choice); kept in step for older builds.
        val RETROWAVE_EFFECTS = booleanPreferencesKey("retrowave_effects")
        val UI_EFFECTS = stringPreferencesKey("ui_effects")
        val PIXEL_BACKDROP = stringPreferencesKey("pixel_backdrop")
        val MANGA_BACKDROP = stringPreferencesKey("manga_backdrop")
        val RPG_BACKDROP = stringPreferencesKey("rpg_backdrop")
        val RETROWAVE_BACKDROP = stringPreferencesKey("retrowave_backdrop")
        val CRT_BACKDROP = stringPreferencesKey("crt_backdrop")
        val GLASS_BACKDROP = stringPreferencesKey("glass_backdrop")
        val XMB_BACKDROP = stringPreferencesKey("xmb_backdrop")
        val XMB_TONE_MOTION = stringPreferencesKey("xmb_tone_motion")
        val PLATFORM_ICON_PACK = stringPreferencesKey("platform_icon_pack")
        val GAME_TITLE_DISPLAY = stringPreferencesKey("game_title_display")
        val GAME_MEDIA_DISPLAY = stringPreferencesKey("game_media_display")
        val SCREENSAVER_DELAY = stringPreferencesKey("screensaver_delay")
        val SCREENSAVER_BACKDROP = stringPreferencesKey("screensaver_backdrop")
        val GLASS_EFFECTS = stringPreferencesKey("glass_effects")
        val REGION_PREFERENCE = stringPreferencesKey("region_preference")
        val FAST_BOOT = booleanPreferencesKey("fast_boot")
        val MUTE_AUDIO = booleanPreferencesKey("mute_audio")
        val COLOR_EMULATION = booleanPreferencesKey("color_emulation")
        val INTERFRAME_BLENDING = booleanPreferencesKey("interframe_blending")
        val OVERSCAN = booleanPreferencesKey("overscan")
        val PIXEL_ACCURACY = booleanPreferencesKey("pixel_accuracy")
        val LOW_LATENCY_HIGH_REFRESH = booleanPreferencesKey("low_latency_high_refresh")
        val RUN_AHEAD = booleanPreferencesKey("run_ahead")
        val AUTO_SAVE_MEMORY = booleanPreferencesKey("auto_save_memory")
        val AUTO_LOAD_MEMORY = booleanPreferencesKey("auto_load_memory")
        val FULL_SCREEN_MODE = booleanPreferencesKey("full_screen_mode")
        val INTRO_ANIMATION = booleanPreferencesKey("intro_animation")
        val SHOW_TOUCH_CONTROLS = booleanPreferencesKey("show_touch_controls")
        val TOUCH_OPACITY = floatPreferencesKey("touch_opacity")
        val TOUCH_OPACITY_PORTRAIT = floatPreferencesKey("touch_opacity_portrait")
        val TOUCH_SCALE = floatPreferencesKey("touch_scale")
        val TOUCH_HAPTICS = stringPreferencesKey("touch_haptics")
        val TOUCH_SLIDE = booleanPreferencesKey("touch_slide_between_buttons")
        val TOUCH_AUTO_HOLD = booleanPreferencesKey("touch_auto_hold")
        val TOUCH_SWAP_HANDS = booleanPreferencesKey("touch_swap_hands")
        val TOUCH_IDLE_FADE = booleanPreferencesKey("touch_idle_fade")
        val TOUCH_DPAD_MODE = stringPreferencesKey("touch_dpad_mode")
        val TOUCH_DPAD_DIAGONAL = floatPreferencesKey("touch_dpad_diagonal")
        val TOUCH_ANALOG_MODE = stringPreferencesKey("touch_analog_mode")
        val TOUCH_ANALOG_DEADZONE = floatPreferencesKey("touch_analog_deadzone")
        val TOUCH_ANALOG_SENSITIVITY = floatPreferencesKey("touch_analog_sensitivity")
        val TOUCH_HIDE_ON_CONTROLLER = booleanPreferencesKey("touch_hide_on_controller")
        val TOUCH_SHOW_MENU = booleanPreferencesKey("touch_show_menu_button")
        val TOUCH_SHOW_FAST_FORWARD = booleanPreferencesKey("touch_show_fast_forward_button")
        const val TOUCH_LAYOUT_PREFIX = "touch_layout_"
        val SHOW_PERFORMANCE_MONITOR = booleanPreferencesKey("show_performance_monitor")
        val PERF_SHOW_FPS = booleanPreferencesKey("perf_show_fps")
        val PERF_SHOW_FRAMETIME = booleanPreferencesKey("perf_show_frametime")
        val PERF_SHOW_RAM = booleanPreferencesKey("perf_show_ram")
        val PERF_SHOW_CORE = booleanPreferencesKey("perf_show_core")
        val PERF_SHOW_SHADER_FAILS = booleanPreferencesKey("perf_show_shader_fails")
        val PERF_SHOW_GRAPH = booleanPreferencesKey("perf_show_graph")
        val PERF_SHOW_CPU = booleanPreferencesKey("perf_show_cpu")
        val PERF_SHOW_GPU = booleanPreferencesKey("perf_show_gpu")
        val PERF_SHOW_BATTERY = booleanPreferencesKey("perf_show_battery")
        val PERF_SHOW_THERMAL = booleanPreferencesKey("perf_show_thermal")
        val PERF_SHOW_SYSTEM = booleanPreferencesKey("perf_show_system")
        val PERF_SHOW_CLOCK = booleanPreferencesKey("perf_show_clock")
        val PERF_HUD_HORIZONTAL = booleanPreferencesKey("perf_hud_horizontal")
        val PERF_HUD_ORDER = stringPreferencesKey("perf_hud_order")
        val PERF_HUD_OPACITY = floatPreferencesKey("perf_hud_opacity")
        val PERF_OVERLAY_SCALE = floatPreferencesKey("perf_overlay_scale")
        val PERF_OVERLAY_POS_X = floatPreferencesKey("perf_overlay_pos_x")
        val PERF_OVERLAY_POS_Y = floatPreferencesKey("perf_overlay_pos_y")
        val PERF_HUD_POSITION = stringPreferencesKey("perf_hud_position")
        val PERF_HUD_POS_LANDSCAPE = stringPreferencesKey("perf_hud_pos_landscape")
        val PERF_HUD_POS_PORTRAIT = stringPreferencesKey("perf_hud_pos_portrait")
        val PERF_HUD_SIZE_LANDSCAPE = stringPreferencesKey("perf_hud_size_landscape")
        val PERF_HUD_SIZE_PORTRAIT = stringPreferencesKey("perf_hud_size_portrait")
        val ZX_KEYBOARD_OPACITY = floatPreferencesKey("zx_keyboard_opacity")
        val ZX_TAPE_MUTED = booleanPreferencesKey("zx_tape_muted")
        val LOG_VERBOSITY = stringPreferencesKey("log_verbosity")
        val FAST_FORWARD_SPEED = floatPreferencesKey("fast_forward_speed")
        val N64_UPSCALE = intPreferencesKey("n64_upscale")
        val N64_RECOMPILER = booleanPreferencesKey("n64_recompiler")
        val PS1_RECOMPILER = booleanPreferencesKey("ps1_recompiler")
        val PS1_RUN_AHEAD = intPreferencesKey("ps1_run_ahead")
        val PS1_RENDERER = stringPreferencesKey("ps1_renderer")
        val PS1_INTERNAL_RESOLUTION = intPreferencesKey("ps1_internal_resolution")
        val PS1_TEXTURE_FILTER = stringPreferencesKey("ps1_texture_filter")
        val PS1_ANISOTROPY = intPreferencesKey("ps1_anisotropy")
        val SKIP_BOOT_ROM = booleanPreferencesKey("skip_boot_rom")
        val CUSTOM_DRIVER_PATH = stringPreferencesKey("custom_driver_path")
        val DRIVER_UPDATE_NOTIFICATIONS = booleanPreferencesKey("driver_update_notifications")
        val DRIVER_UPDATE_CHECK_TIME = longPreferencesKey("driver_update_check_time")
        val APP_UPDATE_AUTO_CHECK = booleanPreferencesKey("app_update_auto_check")
        val APP_UPDATE_NIGHTLY = booleanPreferencesKey("app_update_nightly")
        val APP_UPDATE_CHECK_TIME = longPreferencesKey("app_update_check_time")
        val ART_DOWNLOAD = booleanPreferencesKey("art_download")
        val ART_EXTRAS = booleanPreferencesKey("art_extras")
        val CONSOLE_DIORAMAS = booleanPreferencesKey("console_dioramas")
        val CARTS = booleanPreferencesKey("carts")
        val REAL_LABELS = booleanPreferencesKey("real_labels")
        val CARTS_SPECIAL_EDITIONS = booleanPreferencesKey("carts_special_editions")
        val CARTS_WEAR = booleanPreferencesKey("carts_wear")
        val CARTS_ENGRAVING = stringPreferencesKey("carts_engraving")
        val CARTS_LOOKS = stringPreferencesKey("carts_looks")
        val PS1_ANALOG_MODE = booleanPreferencesKey("ps1_analog_mode")
        val PS1_ANALOG_SENSITIVITY = intPreferencesKey("ps1_analog_sensitivity")
        val PS1_ANALOG_DEADZONE = intPreferencesKey("ps1_analog_deadzone")
        val PS1_ANALOG_IN_DIGITAL = booleanPreferencesKey("ps1_analog_in_digital")
        val N64_EXPANSION_PAK = booleanPreferencesKey("n64_expansion_pak")
        val N64_DISABLE_VI_PROCESSING = booleanPreferencesKey("n64_disable_vi_processing")
        val N64_WEAVE_DEINTERLACING = booleanPreferencesKey("n64_weave_deinterlacing")
        val N64_SUPERSAMPLE_SCANOUT = booleanPreferencesKey("n64_supersample_scanout")
        val N64_VI_OVERCLOCK = intPreferencesKey("n64_vi_overclock")
        val N64_USE_DEFAULT_COUNT_PER_OP = booleanPreferencesKey("n64_use_default_count_per_op")
        val N64_COUNT_PER_OP = intPreferencesKey("n64_count_per_op")
        val N64_USE_DEFAULT_CPU_OVERCLOCK = booleanPreferencesKey("n64_use_default_cpu_overclock")
        val N64_CPU_OVERCLOCK = intPreferencesKey("n64_cpu_overclock")
        val N64_ASYNC_RDP = booleanPreferencesKey("n64_async_rdp")
        val N64_CLAMP_SCISSOR_TO_VI = booleanPreferencesKey("n64_clamp_scissor_to_vi")
        val N64_FASTER_SYNC = booleanPreferencesKey("n64_faster_sync")
        val N64_SKIP_CACHES = booleanPreferencesKey("n64_skip_caches")
        val N64_RSP_TASK_MODE = booleanPreferencesKey("n64_rsp_task_mode")
        val N64_RSP_OVERCLOCK = intPreferencesKey("n64_rsp_overclock")
        val PIN_FASTEST_CORE = booleanPreferencesKey("pin_fastest_core")
        val NGCD_LOAD_SPEED = intPreferencesKey("ngcd_load_speed")
        val ZX_LOAD_SPEED = intPreferencesKey("zx_load_speed")
        val MSX_LOAD_SPEED = intPreferencesKey("msx_load_speed")
        val PSP_DRAWING_THREADS = intPreferencesKey("psp_drawing_threads")
        val PSP_RENDERER = intPreferencesKey("psp_renderer")
        val PSP_RESOLUTION = intPreferencesKey("psp_resolution")
        val PSP_GRAPHICS_OVERLAP = intPreferencesKey("psp_graphics_overlap")
        val PSP_THREAD_PLACEMENT = booleanPreferencesKey("psp_thread_placement")
        val PSP_GE_TIMING = booleanPreferencesKey("psp_ge_timing")
        val PSP_FAST_FILE_IO = booleanPreferencesKey("psp_fast_file_io")
        val PSP_RIGHT_STICK = stringPreferencesKey("psp_right_stick")
        val ZX_TAPE_AUTO = booleanPreferencesKey("zx_tape_auto")
        val BUSY_WAIT_PACING = booleanPreferencesKey("busy_wait_pacing")
        val N64_PAK = stringPreferencesKey("n64_pak")
        val N64_DEBUG_LOGGING = booleanPreferencesKey("n64_debug_logging")
        val ORIENTATION_VERTICAL = booleanPreferencesKey("orientation_vertical")
        val FIRMWARE_PATH = stringPreferencesKey("path_firmware")
        val SAVES_PATH = stringPreferencesKey("path_saves")
        val STATES_PATH = stringPreferencesKey("path_states")
        val SCREENSHOTS_PATH = stringPreferencesKey("path_screenshots")
        val VULKAN_CACHE_PATH = stringPreferencesKey("path_vulkan_cache")
        val PSP_MEMORY_STICK_PATH = stringPreferencesKey("path_psp_memory_stick")
        val ARCADE_ROMS_PATH = stringPreferencesKey("path_arcade_roms")
        val SHADER_PATH = stringPreferencesKey("path_shader")
        val ASPECT_RATIO_MODE = stringPreferencesKey("aspect_ratio_mode")
        val HIDDEN_SYSTEMS = stringSetPreferencesKey("hidden_systems")
        val BACK_SEEN_PADS = stringSetPreferencesKey("back_seen_pads")
        val HAS_DEFAULTS_INITIALIZED = booleanPreferencesKey("has_defaults_initialized")
        val HOTKEYS_PREFIX = "hotkey_combo_"
        // ZX per-core preferences. Encoded as: zx_scheme_<system> = int;
        // zx_bind_<system> = "label=bit,label=bit,..." (labels contain spaces
        // so a single string per system is cleanest); zx_stick_<system> /
        // zx_reverse_<system> = bool.
        val ZX_SCHEME_PREFIX = "zx_scheme_"
        val ZX_BIND_PREFIX = "zx_bind_"
        val ZX_STICK_PREFIX = "zx_stick_"
        val ZX_REVERSE_PREFIX = "zx_reverse_"
        val LAST_DISC_PREFIX = "last_disc_"
    }

    val settings: Flow<EmulatorSettings> = dataStore.data.map { preferences ->
        val romPaths = mutableMapOf<String, MutableSet<String>>()
        val fwPaths = mutableMapOf<String, String>()
        val mappings = mutableMapOf<Int, String>()
        val hotkeys = mutableMapOf<String, List<List<Int>>>()
        val zxSchemes = mutableMapOf<String, Int>()
        val zxBinds = mutableMapOf<String, Map<String, Int>>()
        val zxSticks = mutableMapOf<String, Boolean>()
        val zxReverses = mutableMapOf<String, Boolean>()
        val lastDiscs = mutableMapOf<String, Int>()
        val touchLayouts = mutableMapOf<String, String>()
        val scopedMappings = mutableMapOf<String, MutableMap<Int, String>>()
        val scopedHotkeys = mutableMapOf<String, MutableMap<String, List<List<Int>>>>()

        preferences.asMap().forEach { (key, value) ->
            val name = key.name
            val scopedMapping = if (value is String) ScopedKeys.parse(name, ScopedKeys.MAPPING_PREFIX) else null
            val scopedHotkey = if (value is String) ScopedKeys.parse(name, ScopedKeys.HOTKEY_PREFIX) else null
            if (scopedMapping != null) {
                scopedMapping.second.toIntOrNull()?.let { bit -> scopedMappings.getOrPut(scopedMapping.first) { mutableMapOf() }[bit] = value as String }
            } else if (scopedHotkey != null) {
                scopedHotkeys.getOrPut(scopedHotkey.first) { mutableMapOf() }[scopedHotkey.second] = HotkeyBindings.parse(value as String)
            } else if (name.startsWith(TOUCH_LAYOUT_PREFIX) && value is String) {
                touchLayouts[name.removePrefix(TOUCH_LAYOUT_PREFIX)] = value
            } else if (name.startsWith("rom_path_") && value is String) {
                val system = name.removePrefix("rom_path_")
                romPaths.getOrPut(system) { mutableSetOf() }.add(value)
            } else if (name.startsWith("rom_paths_") && value is Set<*>) {
                val system = name.removePrefix("rom_paths_")
                @Suppress("UNCHECKED_CAST")
                romPaths.getOrPut(system) { mutableSetOf() }.addAll(value as Set<String>)
            } else if (name.startsWith("fw_path_") && value is String) {
                fwPaths[name.removePrefix("fw_path_")] = value
            } else if (name.startsWith("mapping_")) {
                val bit = name.removePrefix("mapping_").toIntOrNull()
                if (bit != null) {
                    mappings[bit] = value.toString()
                }
            } else if (name.startsWith(HOTKEYS_PREFIX) && value is String) {
                val action = name.removePrefix(HOTKEYS_PREFIX)
                // Record the explicit state EVEN when empty: no binding means
                // "user unbind this hotkey" and must override the default below.
                hotkeys[action] = HotkeyBindings.parse(value)
            } else if (name.startsWith(ZX_SCHEME_PREFIX) && value is Int) {
                zxSchemes[name.removePrefix(ZX_SCHEME_PREFIX)] = value
            } else if (name.startsWith(ZX_BIND_PREFIX) && value is String) {
                // "label=bit,label=bit,..." — labels contain spaces (e.g. "SPACE BREAK")
                val system = name.removePrefix(ZX_BIND_PREFIX)
                val binds = mutableMapOf<String, Int>()
                value.split(",").forEach { pair ->
                    val eq = pair.indexOf('=')
                    if (eq > 0) {
                        val label = pair.substring(0, eq).trim()
                        val bit = pair.substring(eq + 1).trim().toIntOrNull()
                        if (label.isNotEmpty() && bit != null) binds[label] = bit
                    }
                }
                zxBinds[system] = binds
            } else if (name.startsWith(ZX_STICK_PREFIX) && value is Boolean) {
                zxSticks[name.removePrefix(ZX_STICK_PREFIX)] = value
            } else if (name.startsWith(ZX_REVERSE_PREFIX) && value is Boolean) {
                zxReverses[name.removePrefix(ZX_REVERSE_PREFIX)] = value
            } else if (name.startsWith(LAST_DISC_PREFIX) && value is Int) {
                lastDiscs[name.removePrefix(LAST_DISC_PREFIX)] = value
            }
        }

        val finalHotkeys = DEFAULT_HOTKEYS.toMutableMap()
        // Explicit user bindings (or explicit unbind = no binding) take
        // precedence over defaults, an action's bindings as a whole. No binding
        // REMOVES the default so the hotkey is genuinely unbound.
        hotkeys.forEach { (action, bindings) ->
            if (bindings.isEmpty()) finalHotkeys.remove(action)
            else finalHotkeys[action] = bindings
        }
        // Show Screensaver came after a button could take Back's place: its default goes there too.
        if (HotkeyAction.SHOW_SCREENSAVER !in hotkeys) {
            val show = showScreensaverDefault(finalHotkeys)
            if (show.isEmpty()) finalHotkeys.remove(HotkeyAction.SHOW_SCREENSAVER)
            else finalHotkeys[HotkeyAction.SHOW_SCREENSAVER] = show
        }

        val rawMap = preferences.asMap()
        
        fun <T> safeGet(key: Preferences.Key<T>, default: T): T {
            val value = rawMap[key]
            return if (value != null && value::class.java == default!!::class.java) {
                @Suppress("UNCHECKED_CAST")
                value as T
            } else {
                default
            }
        }

        fun safeGetString(key: Preferences.Key<String>, default: String): String {
            return rawMap[key]?.toString() ?: default
        }

        val legacyCarts = safeGet(CARTS, true)
        val resolvedMediaDisplay = enumOrDefault(
            safeGetString(GAME_MEDIA_DISPLAY, ""),
            if (legacyCarts) GameMediaDisplay.CARTS_3D else GameMediaDisplay.BOX_ART_2D,
        )

        EmulatorSettings(
            // System and the other themes since removed read as Phobos.
            themeId = ThemeRegistry.find(safeGetString(UI_THEME, ThemeRegistry.DEFAULT_ID)).id,
            uiEffects = when (val rawEffect = safeGetString(UI_EFFECTS, "")) {
                "CARTOUCHE", "CARTRIDGE", "CRT", "RPG", "MANGA" -> UiEffects.NONE
                else -> enumOrDefault(
                    rawEffect,
                    if (safeGet(RETROWAVE_EFFECTS, false)) UiEffects.RETROWAVE else UiEffects.NONE,
                )
            },
            pixelBackdrop = pixelBackdropNamed(safeGetString(PIXEL_BACKDROP, "")),
            mangaBackdrop = mangaBackdropNamed(safeGetString(MANGA_BACKDROP, "")),
            rpgBackdrop = enumOrDefault(safeGetString(RPG_BACKDROP, ""), RpgBackdropScene.LATTICE),
            retrowaveBackdrop = enumOrDefault(safeGetString(RETROWAVE_BACKDROP, ""), RetrowaveBackdropScene.SUNSET),
            crtBackdrop = enumOrDefault(safeGetString(CRT_BACKDROP, ""), CrtBackdropScene.GREEN),
            glassBackdrop = enumOrDefault(safeGetString(GLASS_BACKDROP, ""), GlassBackdropScene.GLOWS),
            xmbBackdrop = enumOrDefault(safeGetString(XMB_BACKDROP, ""), XmbBackdropScene.WAVES),
            xmbToneMotion = enumOrDefault(safeGetString(XMB_TONE_MOTION, ""), XmbToneMotion.TRANSITIONING),
            // The Phobos, Pixel and Manga packs, since removed, read as Systematic.
            platformIconPack = enumOrDefault(safeGetString(PLATFORM_ICON_PACK, ""), PlatformIconPack.SYSTEMATIC),
            gameTitleDisplay = enumOrDefault(safeGetString(GAME_TITLE_DISPLAY, ""), GameTitleDisplay.ENGLISH),
            screensaverDelay = enumOrDefault(safeGetString(SCREENSAVER_DELAY, ""), ScreensaverDelay.OFF),
            screensaverBackdrop = screensaverBackdropNamed(safeGetString(SCREENSAVER_BACKDROP, "")),
            glassEffects = enumOrDefault(safeGetString(GLASS_EFFECTS, GlassEffects.FULL.name), GlassEffects.FULL),
            regionPreference = enumOrDefault(safeGetString(REGION_PREFERENCE, ""), RegionPreference.NTSC_U_NTSC_J_PAL),
            fastBoot = safeGet(FAST_BOOT, false),
            muteAudio = safeGet(MUTE_AUDIO, false),
            colorEmulation = safeGet(COLOR_EMULATION, true),
            interframeBlending = safeGet(INTERFRAME_BLENDING, true),
            overscan = safeGet(OVERSCAN, false),
            pixelAccuracy = safeGet(PIXEL_ACCURACY, true),
            lowLatencyHighRefresh = safeGet(LOW_LATENCY_HIGH_REFRESH, true),
            runAhead = safeGet(RUN_AHEAD, false),
            // Keys are legacy-named (auto_save_memory) for DataStore persistence
            // compatibility — they toggle save STATES, not cart/flash saves.
            autoSaveState = safeGet(AUTO_SAVE_MEMORY, true),
            autoLoadState = safeGet(AUTO_LOAD_MEMORY, false),
            fullScreenMode = safeGet(FULL_SCREEN_MODE, false),
            introAnimation = safeGet(INTRO_ANIMATION, true),
            showTouchControls = safeGet(SHOW_TOUCH_CONTROLS, true),
            touch = preferences.touchPrefs(),
            touchLayouts = touchLayouts,
            showPerformanceMonitor = safeGet(SHOW_PERFORMANCE_MONITOR, false),
            perfShowFps = safeGet(PERF_SHOW_FPS, true),
            perfShowFrameTime = safeGet(PERF_SHOW_FRAMETIME, true),
            perfShowRam = safeGet(PERF_SHOW_RAM, true),
            perfShowCore = safeGet(PERF_SHOW_CORE, true),
            perfShowShaderFails = safeGet(PERF_SHOW_SHADER_FAILS, false),
            perfShowGraph = safeGet(PERF_SHOW_GRAPH, true),
            perfShowCpu = safeGet(PERF_SHOW_CPU, true),
            perfShowGpu = safeGet(PERF_SHOW_GPU, true),
            perfShowBattery = safeGet(PERF_SHOW_BATTERY, false),
            perfShowThermal = safeGet(PERF_SHOW_THERMAL, false),
            perfShowSystem = safeGet(PERF_SHOW_SYSTEM, false),
            perfShowClock = safeGet(PERF_SHOW_CLOCK, false),
            perfHudHorizontal = safeGet(PERF_HUD_HORIZONTAL, false),
            perfHudOrder = safeGetString(PERF_HUD_ORDER, ""),
            perfHudOpacity = safeGet(PERF_HUD_OPACITY, 0.55f),
            perfOverlayScale = safeGet(PERF_OVERLAY_SCALE, 1.0f),
            perfOverlayPosX = safeGet(PERF_OVERLAY_POS_X, 1.0f),
            perfOverlayPosY = safeGet(PERF_OVERLAY_POS_Y, 0.0f),
            perfHudPosition = safeGetString(PERF_HUD_POSITION, ""),
            perfHudPosLandscape = safeGetString(PERF_HUD_POS_LANDSCAPE, ""),
            perfHudPosPortrait = safeGetString(PERF_HUD_POS_PORTRAIT, ""),
            perfHudSizeLandscape = safeGetString(PERF_HUD_SIZE_LANDSCAPE, ""),
            perfHudSizePortrait = safeGetString(PERF_HUD_SIZE_PORTRAIT, ""),
            zxKeyboardOpacity = safeGet(ZX_KEYBOARD_OPACITY, 1.0f),
            zxTapeMuted = safeGet(ZX_TAPE_MUTED, true),  // default ON — only silences the tape stream, not game audio
            logVerbosity = enumOrDefault(safeGetString(LOG_VERBOSITY, ""), LogLevel.INFO),
            fastForwardSpeed = safeGet(FAST_FORWARD_SPEED, 2.0f),
            n64Upscale = safeGet(N64_UPSCALE, 1),
            n64Recompiler = safeGet(N64_RECOMPILER, true),
            ps1Recompiler = safeGet(PS1_RECOMPILER, true),
            ps1RunAhead = safeGet(PS1_RUN_AHEAD, 0).coerceIn(0, 2),
            ps1Renderer = Ps1Renderer.normalize(safeGetString(PS1_RENDERER, Ps1Renderer.SOFTWARE)),
            ps1InternalResolution = Ps1InternalResolution.clamp(safeGet(PS1_INTERNAL_RESOLUTION, Ps1InternalResolution.DEFAULT)),
            ps1TextureFilter = Ps1TextureFilter.normalize(safeGetString(PS1_TEXTURE_FILTER, Ps1TextureFilter.NEAREST)),
            ps1Anisotropy = Ps1Anisotropy.normalize(safeGet(PS1_ANISOTROPY, Ps1Anisotropy.OFF)),
            skipBootRom = safeGet(SKIP_BOOT_ROM, false),
            customDriverPath = safeGetString(CUSTOM_DRIVER_PATH, ""),
            driverUpdateNotifications = safeGet(DRIVER_UPDATE_NOTIFICATIONS, true),
            driverUpdateCheckTime = safeGet(DRIVER_UPDATE_CHECK_TIME, 0L),
            appUpdateAutoCheck = safeGet(APP_UPDATE_AUTO_CHECK, true),
            appUpdateNightly = safeGet(APP_UPDATE_NIGHTLY, false),
            appUpdateCheckTime = safeGet(APP_UPDATE_CHECK_TIME, 0L),
            artDownload = safeGet(ART_DOWNLOAD, true),
            artExtras = safeGet(ART_EXTRAS, true),
            consoleDioramas = safeGet(CONSOLE_DIORAMAS, true),
            carts = resolvedMediaDisplay != GameMediaDisplay.BOX_ART_2D,
            gameMediaDisplay = resolvedMediaDisplay,
            realLabels = safeGet(REAL_LABELS, true),
            cartsSpecialEditions = safeGet(CARTS_SPECIAL_EDITIONS, true),
            cartsWear = safeGet(CARTS_WEAR, true),
            cartsEngraving = safeGet(CARTS_ENGRAVING, "badge"),
            cartsLooks = safeGet(CARTS_LOOKS, ""),
            ps1AnalogMode = safeGet(PS1_ANALOG_MODE, true),
            ps1AnalogSensitivity = Ps1ControllerFeel.clampSensitivity(
                safeGet(PS1_ANALOG_SENSITIVITY, Ps1ControllerFeel.DEFAULT_SENSITIVITY),
            ),
            ps1AnalogDeadzone = Ps1ControllerFeel.clampDeadzone(
                safeGet(PS1_ANALOG_DEADZONE, Ps1ControllerFeel.DEFAULT_DEADZONE),
            ),
            ps1AnalogInDigitalMode = safeGet(PS1_ANALOG_IN_DIGITAL, Ps1ControllerFeel.DEFAULT_ANALOG_IN_DIGITAL),
            n64ExpansionPak = safeGet(N64_EXPANSION_PAK, true),
            n64DisableVIProcessing = safeGet(N64_DISABLE_VI_PROCESSING, false),
            n64WeaveDeinterlacing = safeGet(N64_WEAVE_DEINTERLACING, false),
            n64SupersampleScanout = safeGet(N64_SUPERSAMPLE_SCANOUT, false),
            n64ViOverclock = safeGet(N64_VI_OVERCLOCK, 100),
            n64UseDefaultCountPerOp = safeGet(N64_USE_DEFAULT_COUNT_PER_OP, true),
            n64CountPerOp = safeGet(N64_COUNT_PER_OP, 2),
            n64UseDefaultCpuOverclock = safeGet(N64_USE_DEFAULT_CPU_OVERCLOCK, true),
            n64CpuOverclock = safeGet(N64_CPU_OVERCLOCK, 0),
            n64AsyncRdp = safeGet(N64_ASYNC_RDP, false),
            n64ClampScissorToVi = safeGet(N64_CLAMP_SCISSOR_TO_VI, false),
            n64FasterSync = safeGet(N64_FASTER_SYNC, false),
            n64SkipCaches = safeGet(N64_SKIP_CACHES, false),
            n64RspTaskMode = safeGet(N64_RSP_TASK_MODE, false),
            n64RspOverclock = safeGet(N64_RSP_OVERCLOCK, 1).coerceIn(1, 4),
            pinFastestCore = safeGet(PIN_FASTEST_CORE, true),
            ngcdLoadSpeed = safeGet(NGCD_LOAD_SPEED, 1),
            zxLoadSpeed = safeGet(ZX_LOAD_SPEED, 1),
            msxLoadSpeed = safeGet(MSX_LOAD_SPEED, 1),
            zxTapeAuto = safeGet(ZX_TAPE_AUTO, true),
            busyWaitPacing = safeGet(BUSY_WAIT_PACING, false),
            n64Pak = safeGetString(N64_PAK, "None"),
            n64DebugLogging = safeGet(N64_DEBUG_LOGGING, false),
            orientationVertical = safeGet(ORIENTATION_VERTICAL, false),
            firmwarePath = safeGetString(FIRMWARE_PATH, ""),
            savesPath = safeGetString(SAVES_PATH, ""),
            statesPath = safeGetString(STATES_PATH, ""),
            screenshotsPath = safeGetString(SCREENSHOTS_PATH, ""),
            vulkanCachePath = safeGetString(VULKAN_CACHE_PATH, ""),
            pspMemoryStickPath = safeGetString(PSP_MEMORY_STICK_PATH, ""),
            pspDrawingThreads = safeGet(PSP_DRAWING_THREADS, 0),
            pspRenderer = safeGet(PSP_RENDERER, 0),
            pspResolution = safeGet(PSP_RESOLUTION, 1),
            pspGraphicsOverlap = safeGet(PSP_GRAPHICS_OVERLAP, 0),
            pspThreadPlacement = safeGet(PSP_THREAD_PLACEMENT, false),
            pspGeTiming = safeGet(PSP_GE_TIMING, true),
            pspFastFileIo = safeGet(PSP_FAST_FILE_IO, false),
            pspRightStick = enumOrDefault(safeGetString(PSP_RIGHT_STICK, ""), PspRightStick.OFF),
            arcadeRomsPath = safeGetString(ARCADE_ROMS_PATH, ""),
            shaderPath = safeGetString(SHADER_PATH, ""),
            aspectRatioMode = enumOrDefault(safeGetString(ASPECT_RATIO_MODE, ""), AspectRatioMode.CORE_PROVIDED),
            hiddenSystems = preferences[HIDDEN_SYSTEMS] ?: emptySet(),
            hotkeys = finalHotkeys,
            backSeenPads = preferences[BACK_SEEN_PADS] ?: emptySet(),
            inputMappings = mappings,
            controlOverrides = ControlOverrides(scopedMappings, scopedHotkeys),
            systemRomPaths = romPaths,
            systemFirmwarePaths = fwPaths,
            zxControlScheme = zxSchemes,
            zxKeyBindings = zxBinds,
            zxStickToKeys = zxSticks,
            zxReversePitch = zxReverses,
            lastDisc = lastDiscs,
            hasDefaultsInitialized = safeGet(HAS_DEFAULTS_INITIALIZED, false)
        )
    }

    suspend fun initializeDefaults() {
        dataStore.edit { preferences ->
            if (preferences[HAS_DEFAULTS_INITIALIZED] == true) return@edit
            val defaults = mapOf(
                1 shl 0  to "k:19",  1 shl 1  to "k:20",  1 shl 2  to "k:21",  1 shl 3  to "k:22",
                1 shl 4  to "k:96",  1 shl 5  to "k:97",  1 shl 6  to "k:99",  1 shl 7  to "k:100",
                1 shl 8  to "k:102", 1 shl 9  to "k:103", 1 shl 10 to "k:104", 1 shl 11 to "k:105",
                1 shl 12 to "k:106", 1 shl 13 to "k:107", 1 shl 14 to "k:109", 1 shl 15 to "k:108",
                1 shl 17 to "a:1:0",  1 shl 18 to "a:1:1",  1 shl 19 to "a:0:0",  1 shl 20 to "a:0:1",
                1 shl 21 to "a:14:0", 1 shl 22 to "a:14:1", 1 shl 23 to "a:11:0", 1 shl 24 to "a:11:1"
            )
            defaults.forEach { (bit, binding) -> preferences[stringPreferencesKey("mapping_$bit")] = binding }
            preferences[HAS_DEFAULTS_INITIALIZED] = true
        }
    }

    suspend fun updateInputMapping(aresBit: Int, newBinding: String) {
        dataStore.edit { preferences ->
            val otherBitKey = preferences.asMap().keys.find {
                it.name.startsWith("mapping_") && preferences[it as Preferences.Key<String>] == newBinding
            }
            val bitKey = stringPreferencesKey("mapping_$aresBit")
            val oldBinding = preferences[bitKey]
            if (otherBitKey != null && oldBinding != null) {
                preferences[otherBitKey as Preferences.Key<String>] = oldBinding
                preferences[bitKey] = newBinding
            } else {
                if (otherBitKey != null) preferences.remove(otherBitKey)
                preferences[bitKey] = newBinding
            }
        }
    }

    suspend fun clearInputMapping(aresBit: Int) = dataStore.edit { it.remove(stringPreferencesKey("mapping_$aresBit")) }
    suspend fun clearAllMappings() = dataStore.edit { p ->
        p.asMap().keys.filter { it.name.startsWith("mapping_") }.forEach { p.remove(it) }
        p[HAS_DEFAULTS_INITIALIZED] = true
    }

    suspend fun setTheme(id: String) = dataStore.edit { it[UI_THEME] = id }
    /** Rewrites a stored theme since removed (System among them) as Phobos, which it already reads as. */
    suspend fun rewriteRemovedTheme() = dataStore.edit { p ->
        val stored = p[UI_THEME] ?: return@edit
        if (ThemeRegistry.find(stored).id != stored) p[UI_THEME] = ThemeRegistry.DEFAULT_ID
    }
    suspend fun setUiEffects(effects: UiEffects) = dataStore.edit {
        it[UI_EFFECTS] = effects.name
        it[RETROWAVE_EFFECTS] = effects == UiEffects.RETROWAVE
    }
    suspend fun setPixelBackdrop(scene: PixelBackdropScene) = dataStore.edit { it[PIXEL_BACKDROP] = scene.name }
    suspend fun setMangaBackdrop(scene: MangaBackdropScene) = dataStore.edit { it[MANGA_BACKDROP] = scene.name }
    suspend fun setRpgBackdrop(scene: RpgBackdropScene) = dataStore.edit { it[RPG_BACKDROP] = scene.name }
    suspend fun setRetrowaveBackdrop(scene: RetrowaveBackdropScene) = dataStore.edit { it[RETROWAVE_BACKDROP] = scene.name }
    suspend fun setCrtBackdrop(scene: CrtBackdropScene) = dataStore.edit { it[CRT_BACKDROP] = scene.name }
    suspend fun setGlassBackdrop(scene: GlassBackdropScene) = dataStore.edit { it[GLASS_BACKDROP] = scene.name }
    suspend fun setXmbBackdrop(scene: XmbBackdropScene) = dataStore.edit { it[XMB_BACKDROP] = scene.name }
    suspend fun setXmbToneMotion(motion: XmbToneMotion) = dataStore.edit { it[XMB_TONE_MOTION] = motion.name }
    suspend fun setPlatformIconPack(pack: PlatformIconPack) = dataStore.edit { it[PLATFORM_ICON_PACK] = pack.name }
    suspend fun setGameTitleDisplay(mode: GameTitleDisplay) = dataStore.edit { it[GAME_TITLE_DISPLAY] = mode.name }
    suspend fun setScreensaverDelay(delay: ScreensaverDelay) = dataStore.edit { it[SCREENSAVER_DELAY] = delay.name }
    suspend fun setScreensaverBackdrop(backdrop: CatalogBackdrop) = dataStore.edit { it[SCREENSAVER_BACKDROP] = backdrop.name }
    suspend fun setGlassEffects(level: GlassEffects) = dataStore.edit { it[GLASS_EFFECTS] = level.name }
    suspend fun setRegionPreference(pref: RegionPreference) = dataStore.edit { it[REGION_PREFERENCE] = pref.name }
    suspend fun setFastBoot(enabled: Boolean) = dataStore.edit { it[FAST_BOOT] = enabled }
    suspend fun setMuteAudio(enabled: Boolean) = dataStore.edit { it[MUTE_AUDIO] = enabled }
    suspend fun setColorEmulation(enabled: Boolean) = dataStore.edit { it[COLOR_EMULATION] = enabled }
    suspend fun setInterframeBlending(enabled: Boolean) = dataStore.edit { it[INTERFRAME_BLENDING] = enabled }
    suspend fun setOverscan(enabled: Boolean) = dataStore.edit { it[OVERSCAN] = enabled }
    suspend fun setPixelAccuracy(enabled: Boolean) = dataStore.edit { it[PIXEL_ACCURACY] = enabled }
    suspend fun setLowLatencyHighRefresh(enabled: Boolean) = dataStore.edit { it[LOW_LATENCY_HIGH_REFRESH] = enabled }
    suspend fun setRunAhead(enabled: Boolean) = dataStore.edit { it[RUN_AHEAD] = enabled }
    suspend fun setAutoSaveState(enabled: Boolean) = dataStore.edit { it[AUTO_SAVE_MEMORY] = enabled }
    suspend fun setAutoLoadState(enabled: Boolean) = dataStore.edit { it[AUTO_LOAD_MEMORY] = enabled }
    suspend fun setFullScreenMode(enabled: Boolean) = dataStore.edit { it[FULL_SCREEN_MODE] = enabled }
    suspend fun setIntroAnimation(enabled: Boolean) = dataStore.edit { it[INTRO_ANIMATION] = enabled }
    suspend fun setShowTouchControls(enabled: Boolean) = dataStore.edit { it[SHOW_TOUCH_CONTROLS] = enabled }
    /** Read-modify-write in one transaction, so quick successive edits are not lost. */
    suspend fun updateTouchPrefs(transform: (TouchPrefs) -> TouchPrefs) = dataStore.edit {
        val prefs = transform(it.touchPrefs())
        it[TOUCH_OPACITY] = prefs.opacity.coerceIn(0.1f, 1f)
        it[TOUCH_OPACITY_PORTRAIT] = prefs.opacityPortrait.coerceIn(0.1f, 1f)
        it[TOUCH_SCALE] = prefs.scale.coerceIn(0.5f, 1.8f)
        it[TOUCH_HAPTICS] = prefs.haptics.name
        it[TOUCH_SLIDE] = prefs.slideBetweenButtons
        it[TOUCH_AUTO_HOLD] = prefs.autoHold
        it[TOUCH_SWAP_HANDS] = prefs.swapHands
        it[TOUCH_IDLE_FADE] = prefs.idleFade
        it[TOUCH_DPAD_MODE] = prefs.dpadMode.name
        it[TOUCH_DPAD_DIAGONAL] = prefs.dpadDiagonal.coerceIn(0f, 1f)
        it[TOUCH_ANALOG_MODE] = prefs.analogMode.name
        it[TOUCH_ANALOG_DEADZONE] = prefs.analogDeadzone.coerceIn(0f, 0.5f)
        it[TOUCH_ANALOG_SENSITIVITY] = prefs.analogSensitivity.coerceIn(0.5f, 2f)
        it[TOUCH_HIDE_ON_CONTROLLER] = prefs.hideOnController
        it[TOUCH_SHOW_MENU] = prefs.showMenuButton
        it[TOUCH_SHOW_FAST_FORWARD] = prefs.showFastForwardButton
    }

    private fun Preferences.touchPrefs(): TouchPrefs {
        val raw = asMap()
        // Same type-guarded read as the settings flow: a value of the wrong type falls back.
        fun <T> get(key: Preferences.Key<T>, default: T): T {
            val value = raw[key]
            @Suppress("UNCHECKED_CAST")
            return if (value != null && value::class.java == default!!::class.java) value as T else default
        }
        fun getString(key: Preferences.Key<String>, default: String): String = raw[key]?.toString() ?: default
        val d = TouchPrefs()
        return TouchPrefs(
            opacity = get(TOUCH_OPACITY, d.opacity),
            opacityPortrait = get(TOUCH_OPACITY_PORTRAIT, d.opacityPortrait),
            scale = get(TOUCH_SCALE, d.scale),
            haptics = enumOrDefault(getString(TOUCH_HAPTICS, d.haptics.name), d.haptics),
            slideBetweenButtons = get(TOUCH_SLIDE, d.slideBetweenButtons),
            autoHold = get(TOUCH_AUTO_HOLD, d.autoHold),
            swapHands = get(TOUCH_SWAP_HANDS, d.swapHands),
            idleFade = get(TOUCH_IDLE_FADE, d.idleFade),
            dpadMode = enumOrDefault(getString(TOUCH_DPAD_MODE, d.dpadMode.name), d.dpadMode),
            dpadDiagonal = get(TOUCH_DPAD_DIAGONAL, d.dpadDiagonal),
            analogMode = enumOrDefault(getString(TOUCH_ANALOG_MODE, d.analogMode.name), d.analogMode),
            analogDeadzone = get(TOUCH_ANALOG_DEADZONE, d.analogDeadzone),
            analogSensitivity = get(TOUCH_ANALOG_SENSITIVITY, d.analogSensitivity),
            hideOnController = get(TOUCH_HIDE_ON_CONTROLLER, d.hideOnController),
            showMenuButton = get(TOUCH_SHOW_MENU, d.showMenuButton),
            showFastForwardButton = get(TOUCH_SHOW_FAST_FORWARD, d.showFastForwardButton),
        )
    }
    /** Saves one family/orientation layout; an empty [encoded] string restores the defaults. */
    suspend fun setTouchLayout(layoutKey: String, encoded: String) = dataStore.edit {
        val key = stringPreferencesKey(TOUCH_LAYOUT_PREFIX + layoutKey)
        if (encoded.isEmpty()) it.remove(key) else it[key] = encoded
    }
    suspend fun setShowPerformanceMonitor(enabled: Boolean) = dataStore.edit { it[SHOW_PERFORMANCE_MONITOR] = enabled }
    suspend fun setPerfShowFps(enabled: Boolean) = dataStore.edit { it[PERF_SHOW_FPS] = enabled }
    suspend fun setPerfShowFrameTime(enabled: Boolean) = dataStore.edit { it[PERF_SHOW_FRAMETIME] = enabled }
    suspend fun setPerfShowRam(enabled: Boolean) = dataStore.edit { it[PERF_SHOW_RAM] = enabled }
    suspend fun setPerfShowCore(enabled: Boolean) = dataStore.edit { it[PERF_SHOW_CORE] = enabled }
    suspend fun setPerfShowShaderFails(enabled: Boolean) = dataStore.edit { it[PERF_SHOW_SHADER_FAILS] = enabled }
    suspend fun setPerfShowGraph(enabled: Boolean) = dataStore.edit { it[PERF_SHOW_GRAPH] = enabled }
    suspend fun setPerfShowCpu(enabled: Boolean) = dataStore.edit { it[PERF_SHOW_CPU] = enabled }
    suspend fun setPerfShowGpu(enabled: Boolean) = dataStore.edit { it[PERF_SHOW_GPU] = enabled }
    suspend fun setPerfShowBattery(enabled: Boolean) = dataStore.edit { it[PERF_SHOW_BATTERY] = enabled }
    suspend fun setPerfShowThermal(enabled: Boolean) = dataStore.edit { it[PERF_SHOW_THERMAL] = enabled }
    suspend fun setPerfShowSystem(enabled: Boolean) = dataStore.edit { it[PERF_SHOW_SYSTEM] = enabled }
    suspend fun setPerfShowClock(enabled: Boolean) = dataStore.edit { it[PERF_SHOW_CLOCK] = enabled }
    suspend fun setPerfHudHorizontal(enabled: Boolean) = dataStore.edit { it[PERF_HUD_HORIZONTAL] = enabled }
    suspend fun setPerfHudOrder(order: String) = dataStore.edit { it[PERF_HUD_ORDER] = order }
    suspend fun setPerfHudOpacity(opacity: Float) = dataStore.edit { it[PERF_HUD_OPACITY] = opacity }
    /** Writes every metric toggle of [config] in one edit (used by HUD presets). */
    suspend fun setPerfHudMetrics(config: HudConfig) = dataStore.edit {
        it[PERF_SHOW_FPS] = config.fps
        it[PERF_SHOW_FRAMETIME] = config.frameTime
        it[PERF_SHOW_GRAPH] = config.graph
        it[PERF_SHOW_CPU] = config.cpu
        it[PERF_SHOW_CORE] = config.cpuDetail
        it[PERF_SHOW_GPU] = config.gpu
        it[PERF_SHOW_RAM] = config.ram
        it[PERF_SHOW_BATTERY] = config.battery
        it[PERF_SHOW_THERMAL] = config.thermal
        it[PERF_SHOW_SYSTEM] = config.system
        it[PERF_SHOW_CLOCK] = config.clock
    }
    suspend fun setPerfOverlayScale(scale: Float) = dataStore.edit { it[PERF_OVERLAY_SCALE] = scale }
    /** A place for the monitor, which forgets where it was moved on screen. */
    suspend fun setPerfHudPosition(position: String) = dataStore.edit {
        it[PERF_HUD_POSITION] = position
        it.remove(PERF_HUD_POS_LANDSCAPE)
        it.remove(PERF_HUD_POS_PORTRAIT)
    }
    /**
     * What the monitor's on-screen edit leaves, in one edit: its position, where it was moved in
     * that orientation ([fractions]; null for a place, which forgets where it was moved in both),
     * its size there (null for automatic) and its scale.
     */
    suspend fun savePerfHudEdit(position: String, landscape: Boolean, fractions: String?, size: String?, scale: Float) =
        dataStore.edit {
            it[PERF_HUD_POSITION] = position
            if (fractions != null) {
                it[if (landscape) PERF_HUD_POS_LANDSCAPE else PERF_HUD_POS_PORTRAIT] = fractions
            } else {
                it.remove(PERF_HUD_POS_LANDSCAPE)
                it.remove(PERF_HUD_POS_PORTRAIT)
            }
            val sizeKey = if (landscape) PERF_HUD_SIZE_LANDSCAPE else PERF_HUD_SIZE_PORTRAIT
            if (size != null) it[sizeKey] = size else it.remove(sizeKey)
            it[PERF_OVERLAY_SCALE] = scale
        }
    suspend fun clearPerfHudSizes() = dataStore.edit {
        it.remove(PERF_HUD_SIZE_LANDSCAPE)
        it.remove(PERF_HUD_SIZE_PORTRAIT)
    }
    suspend fun setZxKeyboardOpacity(opacity: Float) = dataStore.edit { it[ZX_KEYBOARD_OPACITY] = opacity.coerceIn(0.2f, 1.0f) }
    suspend fun setZxTapeMuted(muted: Boolean) = dataStore.edit { it[ZX_TAPE_MUTED] = muted }
    suspend fun setLogVerbosity(level: LogLevel) = dataStore.edit { it[LOG_VERBOSITY] = level.name }
    suspend fun setFastForwardSpeed(speed: Float) = dataStore.edit { it[FAST_FORWARD_SPEED] = speed }
    suspend fun setN64Upscale(factor: Int) = dataStore.edit { it[N64_UPSCALE] = factor }
    suspend fun setN64Recompiler(enabled: Boolean) = dataStore.edit { it[N64_RECOMPILER] = enabled }
    suspend fun setPs1Recompiler(enabled: Boolean) = dataStore.edit { it[PS1_RECOMPILER] = enabled }
    suspend fun setPs1RunAhead(frames: Int) = dataStore.edit { it[PS1_RUN_AHEAD] = frames.coerceIn(0, 2) }
    suspend fun setPs1Renderer(renderer: String) = dataStore.edit { it[PS1_RENDERER] = Ps1Renderer.normalize(renderer) }
    suspend fun setPs1InternalResolution(scale: Int) = dataStore.edit {
        it[PS1_INTERNAL_RESOLUTION] = Ps1InternalResolution.clamp(scale)
    }
    suspend fun setPs1TextureFilter(filter: String) = dataStore.edit {
        it[PS1_TEXTURE_FILTER] = Ps1TextureFilter.normalize(filter)
    }
    suspend fun setPs1Anisotropy(aniso: Int) = dataStore.edit {
        it[PS1_ANISOTROPY] = Ps1Anisotropy.normalize(aniso)
    }
    suspend fun setSkipBootRom(enabled: Boolean) = dataStore.edit { it[SKIP_BOOT_ROM] = enabled }
    suspend fun setCustomDriverPath(path: String) = dataStore.edit { it[CUSTOM_DRIVER_PATH] = path }
    suspend fun setDriverUpdateNotifications(enabled: Boolean) = dataStore.edit { it[DRIVER_UPDATE_NOTIFICATIONS] = enabled }
    suspend fun setDriverUpdateCheckTime(time: Long) = dataStore.edit { it[DRIVER_UPDATE_CHECK_TIME] = time }
    suspend fun setAppUpdateAutoCheck(enabled: Boolean) = dataStore.edit { it[APP_UPDATE_AUTO_CHECK] = enabled }
    suspend fun setAppUpdateNightly(enabled: Boolean) = dataStore.edit { it[APP_UPDATE_NIGHTLY] = enabled }
    suspend fun setAppUpdateCheckTime(time: Long) = dataStore.edit { it[APP_UPDATE_CHECK_TIME] = time }
    suspend fun setArtDownload(enabled: Boolean) = dataStore.edit { it[ART_DOWNLOAD] = enabled }
    suspend fun setArtExtras(enabled: Boolean) = dataStore.edit { it[ART_EXTRAS] = enabled }
    suspend fun setConsoleDioramas(enabled: Boolean) = dataStore.edit { it[CONSOLE_DIORAMAS] = enabled }
    suspend fun applyDioramasPreset(preset: DioramasPreset) = dataStore.edit {
        it[CONSOLE_DIORAMAS] = preset.consoleDioramas
        it[GAME_MEDIA_DISPLAY] = preset.gameMediaDisplay.name
        it[CARTS] = preset.gameMediaDisplay != GameMediaDisplay.BOX_ART_2D
    }
    suspend fun setGameMediaDisplay(mode: GameMediaDisplay) = dataStore.edit {
        it[GAME_MEDIA_DISPLAY] = mode.name
        it[CARTS] = mode != GameMediaDisplay.BOX_ART_2D
    }
    suspend fun setCarts(enabled: Boolean) = dataStore.edit {
        it[CARTS] = enabled
        it[GAME_MEDIA_DISPLAY] = if (enabled) GameMediaDisplay.CARTS_3D.name else GameMediaDisplay.BOX_ART_2D.name
    }
    suspend fun setRealLabels(enabled: Boolean) = dataStore.edit { it[REAL_LABELS] = enabled }
    suspend fun setCartsSpecialEditions(enabled: Boolean) = dataStore.edit { it[CARTS_SPECIAL_EDITIONS] = enabled }
    suspend fun setCartsWear(enabled: Boolean) = dataStore.edit { it[CARTS_WEAR] = enabled }
    suspend fun setCartsEngraving(value: String) = dataStore.edit { it[CARTS_ENGRAVING] = value }
    suspend fun setCartsLooks(value: String) = dataStore.edit { it[CARTS_LOOKS] = value }
    suspend fun setPs1AnalogMode(enabled: Boolean) = dataStore.edit { it[PS1_ANALOG_MODE] = enabled }
    suspend fun setPs1AnalogSensitivity(percent: Int) = dataStore.edit {
        it[PS1_ANALOG_SENSITIVITY] = Ps1ControllerFeel.clampSensitivity(percent)
    }
    suspend fun setPs1AnalogDeadzone(percent: Int) = dataStore.edit {
        it[PS1_ANALOG_DEADZONE] = Ps1ControllerFeel.clampDeadzone(percent)
    }
    suspend fun setPs1AnalogInDigitalMode(enabled: Boolean) = dataStore.edit { it[PS1_ANALOG_IN_DIGITAL] = enabled }
    suspend fun setOrientationMode(vertical: Boolean) = dataStore.edit { it[ORIENTATION_VERTICAL] = vertical }
    suspend fun setN64ExpansionPak(enabled: Boolean) = dataStore.edit { it[N64_EXPANSION_PAK] = enabled }
    suspend fun setN64DisableVIProcessing(enabled: Boolean) = dataStore.edit { it[N64_DISABLE_VI_PROCESSING] = enabled }
    suspend fun setN64WeaveDeinterlacing(enabled: Boolean) = dataStore.edit { it[N64_WEAVE_DEINTERLACING] = enabled }
    suspend fun setN64SupersampleScanout(enabled: Boolean) = dataStore.edit { it[N64_SUPERSAMPLE_SCANOUT] = enabled }
    suspend fun setN64ViOverclock(percent: Int) = dataStore.edit { it[N64_VI_OVERCLOCK] = percent }
    suspend fun setN64UseDefaultCountPerOp(enabled: Boolean) = dataStore.edit { it[N64_USE_DEFAULT_COUNT_PER_OP] = enabled }
    suspend fun setN64CountPerOp(value: Int) = dataStore.edit { it[N64_COUNT_PER_OP] = value }
    suspend fun setN64UseDefaultCpuOverclock(enabled: Boolean) = dataStore.edit { it[N64_USE_DEFAULT_CPU_OVERCLOCK] = enabled }
    suspend fun setN64CpuOverclock(factor: Int) = dataStore.edit { it[N64_CPU_OVERCLOCK] = factor }
    suspend fun setN64AsyncRdp(enabled: Boolean) = dataStore.edit { it[N64_ASYNC_RDP] = enabled }
    suspend fun setN64ClampScissorToVi(enabled: Boolean) = dataStore.edit { it[N64_CLAMP_SCISSOR_TO_VI] = enabled }
    suspend fun setN64FasterSync(enabled: Boolean) = dataStore.edit { it[N64_FASTER_SYNC] = enabled }
    suspend fun setN64SkipCaches(enabled: Boolean) = dataStore.edit { it[N64_SKIP_CACHES] = enabled }
    suspend fun setN64RspTaskMode(enabled: Boolean) = dataStore.edit { it[N64_RSP_TASK_MODE] = enabled }
    suspend fun setN64RspOverclock(factor: Int) = dataStore.edit { it[N64_RSP_OVERCLOCK] = factor.coerceIn(1, 4) }
    suspend fun setPinFastestCore(enabled: Boolean) = dataStore.edit { it[PIN_FASTEST_CORE] = enabled }
    suspend fun setNgcdLoadSpeed(speed: Int) = dataStore.edit { it[NGCD_LOAD_SPEED] = speed }
    suspend fun setZxLoadSpeed(speed: Int) = dataStore.edit { it[ZX_LOAD_SPEED] = speed }
    suspend fun setMsxLoadSpeed(speed: Int) = dataStore.edit { it[MSX_LOAD_SPEED] = speed }
    suspend fun setPspDrawingThreads(threads: Int) = dataStore.edit { it[PSP_DRAWING_THREADS] = threads }
    suspend fun setPspRenderer(renderer: Int) = dataStore.edit { it[PSP_RENDERER] = renderer }
    suspend fun setPspResolution(scale: Int) = dataStore.edit { it[PSP_RESOLUTION] = scale }
    suspend fun setPspGraphicsOverlap(mode: Int) = dataStore.edit { it[PSP_GRAPHICS_OVERLAP] = mode }
    suspend fun setPspThreadPlacement(enabled: Boolean) = dataStore.edit { it[PSP_THREAD_PLACEMENT] = enabled }
    suspend fun setPspGeTiming(psp: Boolean) = dataStore.edit { it[PSP_GE_TIMING] = psp }
    suspend fun setPspFastFileIo(fast: Boolean) = dataStore.edit { it[PSP_FAST_FILE_IO] = fast }
    suspend fun setPspRightStick(choice: PspRightStick) = dataStore.edit { it[PSP_RIGHT_STICK] = choice.name }
    suspend fun setZxTapeAuto(enabled: Boolean) = dataStore.edit { it[ZX_TAPE_AUTO] = enabled }
    suspend fun setBusyWaitPacing(enabled: Boolean) = dataStore.edit { it[BUSY_WAIT_PACING] = enabled }
    suspend fun setN64Pak(pak: String) = dataStore.edit { it[N64_PAK] = pak }
    suspend fun setN64DebugLogging(enabled: Boolean) = dataStore.edit { it[N64_DEBUG_LOGGING] = enabled }
    suspend fun setGlobalPath(key: Preferences.Key<String>, path: String) = dataStore.edit { it[key] = path }
    suspend fun setVulkanCachePath(path: String) = dataStore.edit { it[VULKAN_CACHE_PATH] = path }
    suspend fun setShaderPath(path: String) = dataStore.edit { it[SHADER_PATH] = path }
    suspend fun setAspectRatioMode(mode: AspectRatioMode) = dataStore.edit { it[ASPECT_RATIO_MODE] = mode.name }

    suspend fun addSystemRomPath(system: String, path: String) = dataStore.edit { p ->
        val key = stringSetPreferencesKey("rom_paths_$system")
        p[key] = (p[key] ?: emptySet()) + path
    }
    suspend fun removeSystemRomPath(system: String, path: String) = dataStore.edit { p ->
        val key = stringSetPreferencesKey("rom_paths_$system")
        val next = (p[key] ?: emptySet()) - path
        if (next.isEmpty()) p.remove(key) else p[key] = next
    }
    suspend fun setSystemRomPath(system: String, path: String) = addSystemRomPath(system, path)
    suspend fun setSystemFirmwarePath(system: String, path: String) = dataStore.edit { it[stringPreferencesKey("fw_path_$system")] = path }
    suspend fun setSystemVisibility(system: String, visible: Boolean) = dataStore.edit { p ->
        val current = p[HIDDEN_SYSTEMS] ?: emptySet()
        p[HIDDEN_SYSTEMS] = if (visible) current - system else current + system
    }
    /** [key] is a system, or "system/game" for one game. */
    suspend fun setZxControlScheme(key: String, scheme: Int) = dataStore.edit { it[intPreferencesKey(ZX_SCHEME_PREFIX + key)] = scheme }
    suspend fun setLastDisc(game: String, disc: Int) = dataStore.edit { it[intPreferencesKey(LAST_DISC_PREFIX + game)] = disc }
    suspend fun setZxStickToKeys(system: String, enabled: Boolean) = dataStore.edit { it[booleanPreferencesKey(ZX_STICK_PREFIX + system)] = enabled }
    suspend fun setZxReversePitch(system: String, enabled: Boolean) = dataStore.edit { it[booleanPreferencesKey(ZX_REVERSE_PREFIX + system)] = enabled }
    suspend fun setZxKeyBinding(system: String, label: String, bit: Int) = dataStore.edit { p ->
        // Merge into the per-system "label=bit,label=bit" string.
        val key = stringPreferencesKey(ZX_BIND_PREFIX + system)
        val current = p[key] ?: ""
        val binds = mutableMapOf<String, Int>()
        current.split(",").forEach { pair ->
            val eq = pair.indexOf('=')
            if (eq > 0) {
                val l = pair.substring(0, eq).trim()
                val b = pair.substring(eq + 1).trim().toIntOrNull()
                if (l.isNotEmpty() && b != null) binds[l] = b
            }
        }
        if (bit == 0) binds.remove(label) else binds[label] = bit
        p[key] = binds.entries.joinToString(",") { (l, b) -> "$l=$b" }
    }

    /** Several global hotkeys in one edit: each action's bindings, or none to unbind it. */
    suspend fun setHotkeys(changes: Map<String, List<List<Int>>>) = dataStore.edit { p ->
        changes.forEach { (action, bindings) -> p[stringPreferencesKey(HOTKEYS_PREFIX + action)] = HotkeyBindings.encode(bindings) }
    }

    /** Every global hotkey back to its default: the player's own bindings and unbindings go. */
    suspend fun clearHotkeys() = dataStore.edit { p ->
        p.asMap().keys.filter { it.name.startsWith(HOTKEYS_PREFIX) }.forEach { p.remove(it) }
    }

    /** Adds a controller (its InputDevice descriptor) seen sending Back; resetting the hotkeys keeps the list. */
    suspend fun addBackSeenPad(descriptor: String) = dataStore.edit { p ->
        p[BACK_SEEN_PADS] = p[BACK_SEEN_PADS].orEmpty() + descriptor
    }

    /** All consoles' hotkeys and consoles' and games' (by scope) in one edit: an action's bindings, none to unbind. */
    suspend fun setHotkeysEverywhere(global: Map<String, List<List<Int>>>, scoped: Map<String, Map<String, List<List<Int>>>>) =
        dataStore.edit { p ->
            global.forEach { (action, bindings) -> p[stringPreferencesKey(HOTKEYS_PREFIX + action)] = HotkeyBindings.encode(bindings) }
            scoped.forEach { (scope, changes) ->
                changes.forEach { (action, bindings) -> p[stringPreferencesKey(ScopedKeys.hotkey(scope, action))] = HotkeyBindings.encode(bindings) }
            }
        }

    /** A console's or game's binding changes in one edit: a binding, "" to unbind, null to inherit. */
    suspend fun setScopedMappings(scope: String, changes: Map<Int, String?>) = dataStore.edit { p ->
        changes.forEach { (bit, binding) ->
            val key = stringPreferencesKey(ScopedKeys.mapping(scope, bit))
            if (binding == null) p.remove(key) else p[key] = binding
        }
    }
    /** A console's or game's hotkey: its bindings, none to unbind, null to inherit. */
    suspend fun setScopedHotkey(scope: String, action: String, bindings: List<List<Int>>?) = dataStore.edit { p ->
        val key = stringPreferencesKey(ScopedKeys.hotkey(scope, action))
        if (bindings == null) p.remove(key) else p[key] = HotkeyBindings.encode(bindings)
    }
    /** Several console or game hotkeys in one edit: each action's bindings, none to unbind, null to inherit. */
    suspend fun setScopedHotkeys(scope: String, changes: Map<String, List<List<Int>>?>) = dataStore.edit { p ->
        changes.forEach { (action, bindings) ->
            val key = stringPreferencesKey(ScopedKeys.hotkey(scope, action))
            if (bindings == null) p.remove(key) else p[key] = HotkeyBindings.encode(bindings)
        }
    }
    /** Every button binding [scope] changes, back to inheriting. */
    suspend fun clearScopedMappings(scope: String) = dataStore.edit { p ->
        p.asMap().keys.filter { ScopedKeys.parse(it.name, ScopedKeys.MAPPING_PREFIX)?.first == scope }.forEach { p.remove(it) }
    }
    /** Every hotkey [scope] changes, back to inheriting. */
    suspend fun clearScopedHotkeys(scope: String) = dataStore.edit { p ->
        p.asMap().keys.filter { ScopedKeys.parse(it.name, ScopedKeys.HOTKEY_PREFIX)?.first == scope }.forEach { p.remove(it) }
    }
    suspend fun resetDefaultMapping() {
        dataStore.edit { p ->
            p.asMap().keys.filter { it.name.startsWith("mapping_") }.forEach { p.remove(it) }
            p[HAS_DEFAULTS_INITIALIZED] = false
        }
        initializeDefaults()
    }
}
