package com.phobos.emulator.data

import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.PreferenceDataStoreFactory
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.booleanPreferencesKey
import androidx.datastore.preferences.core.edit
import androidx.datastore.preferences.core.intPreferencesKey
import androidx.datastore.preferences.core.stringPreferencesKey
import com.phobos.emulator.LogLevel
import com.phobos.emulator.input.ControlLevel
import com.phobos.emulator.input.HotkeyAction
import com.phobos.emulator.ui.hud.HudConfig
import com.phobos.emulator.ui.touch.AnalogMode
import com.phobos.emulator.ui.touch.DpadMode
import com.phobos.emulator.ui.touch.HapticLevel
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

/**
 * Core emulation, video, audio, N64, path, input-mapping and HUD settings in the settings file: their
 * defaults, round-trip persistence under the keys older builds wrote, fallbacks for malformed values,
 * clamping where the setters clamp, and the per-console / per-game control and path overrides.
 */
class EmulationSettingsTest {
    @get:Rule
    val folder = TemporaryFolder()

    /** The settings file opened as the app opens it at each start; [use] runs with it open, and it's closed after. */
    private fun withStore(use: suspend (SettingsStore, DataStore<Preferences>) -> Unit) = runBlocking {
        val job = SupervisorJob()
        val file = folder.root.resolve("settings.preferences_pb")
        val dataStore = PreferenceDataStoreFactory.create(scope = CoroutineScope(Dispatchers.IO + job)) { file }
        try {
            use(SettingsStore(dataStore), dataStore)
        } finally {
            job.cancelAndJoin()
        }
    }

    @Test
    fun coreEmulationVideoAudioAndSystemDefaults() {
        withStore { store, _ ->
            val s = store.settings.first()
            assertEquals("fastBoot", false, s.fastBoot)
            assertEquals("muteAudio", false, s.muteAudio)
            assertEquals("colorEmulation", true, s.colorEmulation)
            assertEquals("interframeBlending", true, s.interframeBlending)
            assertEquals("overscan", false, s.overscan)
            assertEquals("runAhead", false, s.runAhead)
            assertEquals("autoSaveState", true, s.autoSaveState)
            assertEquals("autoLoadState", false, s.autoLoadState)
            assertEquals("fullScreenMode", false, s.fullScreenMode)
            assertEquals("showTouchControls", true, s.showTouchControls)
            assertEquals("regionPreference", RegionPreference.NTSC_U_NTSC_J_PAL, s.regionPreference)
            assertEquals("glassEffects", GlassEffects.FULL, s.glassEffects)
            assertEquals("screensaverDelay", ScreensaverDelay.OFF, s.screensaverDelay)
            assertEquals("aspectRatioMode", AspectRatioMode.CORE_PROVIDED, s.aspectRatioMode)
            assertEquals("logVerbosity", LogLevel.INFO, s.logVerbosity)
            assertEquals("fastForwardSpeed", 2.0f, s.fastForwardSpeed, 0f)
            assertEquals("zxKeyboardOpacity", 1.0f, s.zxKeyboardOpacity, 0f)
            assertEquals("zxTapeMuted", true, s.zxTapeMuted)
            assertEquals("orientationVertical", false, s.orientationVertical)

            assertEquals("n64Upscale", 1, s.n64Upscale)
            assertEquals("n64Recompiler", true, s.n64Recompiler)
            assertEquals("skipBootRom", false, s.skipBootRom)
            assertEquals("ps1AnalogMode", true, s.ps1AnalogMode)
            assertEquals("n64ExpansionPak", true, s.n64ExpansionPak)
            assertEquals("n64DisableVIProcessing", false, s.n64DisableVIProcessing)
            assertEquals("n64WeaveDeinterlacing", false, s.n64WeaveDeinterlacing)
            assertEquals("n64SupersampleScanout", false, s.n64SupersampleScanout)
            assertEquals("n64ViOverclock", 100, s.n64ViOverclock)
            assertEquals("n64UseDefaultCountPerOp", true, s.n64UseDefaultCountPerOp)
            assertEquals("n64CountPerOp", 2, s.n64CountPerOp)
            assertEquals("n64UseDefaultCpuOverclock", true, s.n64UseDefaultCpuOverclock)
            assertEquals("n64CpuOverclock", 0, s.n64CpuOverclock)
            assertEquals("n64AsyncRdp", false, s.n64AsyncRdp)
            assertEquals("n64ClampScissorToVi", false, s.n64ClampScissorToVi)
            assertEquals("n64FasterSync", false, s.n64FasterSync)
            assertEquals("n64SkipCaches", false, s.n64SkipCaches)
            assertEquals("n64RspTaskMode", false, s.n64RspTaskMode)
            assertEquals("n64RspOverclock", 1, s.n64RspOverclock)
            assertEquals("pinFastestCore", true, s.pinFastestCore)
            assertEquals("ngcdLoadSpeed", 1, s.ngcdLoadSpeed)
            assertEquals("zxLoadSpeed", 1, s.zxLoadSpeed)
            assertEquals("msxLoadSpeed", 1, s.msxLoadSpeed)
            assertEquals("zxTapeAuto", true, s.zxTapeAuto)
            assertEquals("busyWaitPacing", false, s.busyWaitPacing)
            assertEquals("n64Pak", "Auto", s.n64Pak)
            assertEquals("n64DebugLogging", false, s.n64DebugLogging)

            assertEquals("pspGeTiming", true, s.pspGeTiming)
            assertEquals("pspFastFileIo", false, s.pspFastFileIo)
            assertEquals("driverUpdateNotifications", true, s.driverUpdateNotifications)
            assertEquals("driverUpdateCheckTime", 0L, s.driverUpdateCheckTime)
            assertEquals("appUpdateAutoCheck", true, s.appUpdateAutoCheck)
            assertEquals("appUpdateNightly", false, s.appUpdateNightly)
            assertEquals("appUpdateCheckTime", 0L, s.appUpdateCheckTime)
            assertEquals("realLabels", true, s.realLabels)
            assertEquals("cartsSpecialEditions", true, s.cartsSpecialEditions)
            assertEquals("cartsWear", true, s.cartsWear)
            assertEquals("cartsEngraving", "badge", s.cartsEngraving)
            assertEquals("cartsLooks", "", s.cartsLooks)
            assertEquals("firmwarePath", "", s.firmwarePath)
            assertEquals("savesPath", "", s.savesPath)
            assertEquals("statesPath", "", s.statesPath)
            assertEquals("screenshotsPath", "", s.screenshotsPath)
            assertEquals("vulkanCachePath", "", s.vulkanCachePath)
            assertEquals("pspMemoryStickPath", "", s.pspMemoryStickPath)
            assertEquals("arcadeRomsPath", "", s.arcadeRomsPath)
            assertEquals("shaderPath", "", s.shaderPath)
            assertEquals("customDriverPath", "", s.customDriverPath)
            assertEquals("inputMappings", emptyMap<Int, String>(), s.inputMappings)
            assertEquals("systemRomPaths", emptyMap<String, Set<String>>(), s.systemRomPaths)
            assertEquals("systemFirmwarePaths", emptyMap<String, String>(), s.systemFirmwarePaths)
            assertEquals("lastDisc", emptyMap<String, Int>(), s.lastDisc)
            assertEquals("hasDefaultsInitialized", false, s.hasDefaultsInitialized)

            assertEquals("performance monitor off by default", false, s.showPerformanceMonitor)
            assertEquals(true, s.perfShowFps)
            assertEquals(true, s.perfShowFrameTime)
            assertEquals(true, s.perfShowRam)
            assertEquals(true, s.perfShowCore)
            assertEquals(false, s.perfShowShaderFails)
            assertEquals(true, s.perfShowGraph)
            assertEquals(true, s.perfShowCpu)
            assertEquals(true, s.perfShowGpu)
            assertEquals(false, s.perfShowBattery)
            assertEquals(false, s.perfShowThermal)
            assertEquals(false, s.perfShowSystem)
            assertEquals(false, s.perfShowClock)
            assertEquals(false, s.perfHudHorizontal)
            assertEquals("", s.perfHudOrder)
            assertEquals(0.55f, s.perfHudOpacity, 0f)
            assertEquals(1.0f, s.perfOverlayScale, 0f)
            assertEquals(1.0f, s.perfOverlayPosX, 0f)
            assertEquals(0.0f, s.perfOverlayPosY, 0f)
        }
    }

    @Test
    fun coreSettingsRoundTripUnderTheirPersistedKeys() {
        withStore { store, dataStore ->
            store.setFastBoot(true)
            store.setMuteAudio(true)
            store.setColorEmulation(false)
            store.setInterframeBlending(false)
            store.setOverscan(true)
            store.setRunAhead(true)
            store.setAutoSaveState(false)
            store.setAutoLoadState(true)
            store.setFullScreenMode(true)
            store.setShowTouchControls(false)
            store.setOrientationMode(true)
            store.setZxKeyboardOpacity(0.5f)
            store.setZxTapeMuted(false)
            store.setLogVerbosity(LogLevel.WARN)
            store.setFastForwardSpeed(4.5f)
            store.setRegionPreference(RegionPreference.PAL_NTSC_U_NTSC_J)
            store.setGlassEffects(GlassEffects.SUBTLE)
            store.setScreensaverDelay(ScreensaverDelay.FIVE_MINUTES)
            store.setAspectRatioMode(AspectRatioMode.INTEGER_SCALED)
            store.setN64Upscale(4)
            store.setN64Recompiler(false)
            store.setSkipBootRom(true)
            store.setPs1AnalogMode(false)
            store.setN64ExpansionPak(false)
            store.setN64DisableVIProcessing(true)
            store.setN64WeaveDeinterlacing(true)
            store.setN64SupersampleScanout(true)
            store.setN64ViOverclock(150)
            store.setN64UseDefaultCountPerOp(false)
            store.setN64CountPerOp(5)
            store.setN64UseDefaultCpuOverclock(false)
            store.setN64CpuOverclock(3)
            store.setN64AsyncRdp(true)
            store.setN64ClampScissorToVi(true)
            store.setN64FasterSync(true)
            store.setN64SkipCaches(true)
            store.setN64RspTaskMode(true)
            store.setN64RspOverclock(4)
            store.setPinFastestCore(false)
            store.setNgcdLoadSpeed(4)
            store.setZxLoadSpeed(8)
            store.setMsxLoadSpeed(2)
            store.setZxTapeAuto(false)
            store.setBusyWaitPacing(true)
            store.setN64Pak("Rumble Pak")
            store.setN64DebugLogging(true)
            store.setPspGeTiming(false)
            store.setPspFastFileIo(true)
            store.setCustomDriverPath("/drivers/turnip")
            store.setDriverUpdateNotifications(false)
            store.setDriverUpdateCheckTime(123_456L)
            store.setAppUpdateAutoCheck(false)
            store.setAppUpdateNightly(true)
            store.setAppUpdateCheckTime(654_321L)
            store.setRealLabels(false)
            store.setCartsSpecialEditions(false)
            store.setCartsWear(false)
            store.setCartsEngraving("lines")
            store.setCartsLooks("g:1|finish|#112233")
            store.setGlobalPath(SettingsStore.FIRMWARE_PATH, "/fw")
            store.setGlobalPath(SettingsStore.SAVES_PATH, "/saves")
            store.setGlobalPath(SettingsStore.STATES_PATH, "/states")
            store.setGlobalPath(SettingsStore.SCREENSHOTS_PATH, "/shots")
            store.setVulkanCachePath("/vk")
            store.setGlobalPath(SettingsStore.PSP_MEMORY_STICK_PATH, "/ms")
            store.setGlobalPath(SettingsStore.ARCADE_ROMS_PATH, "/roms")
            store.setShaderPath("/shaders")
            store.setShowPerformanceMonitor(true)
            store.setPerfShowFps(false)
            store.setPerfShowFrameTime(false)
            store.setPerfShowRam(false)
            store.setPerfShowCore(false)
            store.setPerfShowShaderFails(true)
            store.setPerfShowGraph(false)
            store.setPerfShowCpu(false)
            store.setPerfShowGpu(false)
            store.setPerfShowBattery(true)
            store.setPerfShowThermal(true)
            store.setPerfShowSystem(true)
            store.setPerfShowClock(true)
            store.setPerfHudHorizontal(true)
            store.setPerfHudOrder("FPS,CLOCK")
            store.setPerfHudOpacity(0.7f)
            store.setPerfOverlayScale(1.25f)

            val raw = dataStore.data.first()
            // Legacy key names must stay so existing installs keep their choices.
            assertEquals(false, raw[booleanPreferencesKey("auto_save_memory")])
            assertEquals(true, raw[booleanPreferencesKey("auto_load_memory")])
            assertEquals(false, raw[booleanPreferencesKey("color_emulation")])
            assertEquals(false, raw[booleanPreferencesKey("interframe_blending")])
            assertEquals(true, raw[booleanPreferencesKey("overscan")])
            assertEquals(true, raw[booleanPreferencesKey("full_screen_mode")])
            assertEquals(4.5f, raw[SettingsStore.FAST_FORWARD_SPEED])
            assertEquals("INTEGER_SCALED", raw[stringPreferencesKey("aspect_ratio_mode")])
        }
        withStore { store, _ ->
            val s = store.settings.first()
            assertEquals(true, s.fastBoot)
            assertEquals(true, s.muteAudio)
            assertEquals(false, s.colorEmulation)
            assertEquals(false, s.interframeBlending)
            assertEquals(true, s.overscan)
            assertEquals(true, s.runAhead)
            assertEquals(false, s.autoSaveState)
            assertEquals(true, s.autoLoadState)
            assertEquals(true, s.fullScreenMode)
            assertEquals(false, s.showTouchControls)
            assertEquals(true, s.orientationVertical)
            assertEquals(0.5f, s.zxKeyboardOpacity, 0f)
            assertEquals(false, s.zxTapeMuted)
            assertEquals(LogLevel.WARN, s.logVerbosity)
            assertEquals(4.5f, s.fastForwardSpeed, 0f)
            assertEquals(RegionPreference.PAL_NTSC_U_NTSC_J, s.regionPreference)
            assertEquals(GlassEffects.SUBTLE, s.glassEffects)
            assertEquals(ScreensaverDelay.FIVE_MINUTES, s.screensaverDelay)
            assertEquals(AspectRatioMode.INTEGER_SCALED, s.aspectRatioMode)

            assertEquals(4, s.n64Upscale)
            assertEquals(false, s.n64Recompiler)
            assertEquals(true, s.skipBootRom)
            assertEquals(false, s.ps1AnalogMode)
            assertEquals(false, s.n64ExpansionPak)
            assertEquals(true, s.n64DisableVIProcessing)
            assertEquals(true, s.n64WeaveDeinterlacing)
            assertEquals(true, s.n64SupersampleScanout)
            assertEquals(150, s.n64ViOverclock)
            assertEquals(false, s.n64UseDefaultCountPerOp)
            assertEquals(5, s.n64CountPerOp)
            assertEquals(false, s.n64UseDefaultCpuOverclock)
            assertEquals(3, s.n64CpuOverclock)
            assertEquals(true, s.n64AsyncRdp)
            assertEquals(true, s.n64ClampScissorToVi)
            assertEquals(true, s.n64FasterSync)
            assertEquals(true, s.n64SkipCaches)
            assertEquals(true, s.n64RspTaskMode)
            assertEquals(4, s.n64RspOverclock)
            assertEquals(false, s.pinFastestCore)
            assertEquals(4, s.ngcdLoadSpeed)
            assertEquals(8, s.zxLoadSpeed)
            assertEquals(2, s.msxLoadSpeed)
            assertEquals(false, s.zxTapeAuto)
            assertEquals(true, s.busyWaitPacing)
            assertEquals("Rumble Pak", s.n64Pak)
            assertEquals(true, s.n64DebugLogging)
            assertEquals(false, s.pspGeTiming)
            assertEquals(true, s.pspFastFileIo)
            assertEquals("/drivers/turnip", s.customDriverPath)
            assertEquals(false, s.driverUpdateNotifications)
            assertEquals(123_456L, s.driverUpdateCheckTime)
            assertEquals(false, s.appUpdateAutoCheck)
            assertEquals(true, s.appUpdateNightly)
            assertEquals(654_321L, s.appUpdateCheckTime)
            assertEquals(false, s.realLabels)
            assertEquals(false, s.cartsSpecialEditions)
            assertEquals(false, s.cartsWear)
            assertEquals("lines", s.cartsEngraving)
            assertEquals("g:1|finish|#112233", s.cartsLooks)
            assertEquals("/fw", s.firmwarePath)
            assertEquals("/saves", s.savesPath)
            assertEquals("/states", s.statesPath)
            assertEquals("/shots", s.screenshotsPath)
            assertEquals("/vk", s.vulkanCachePath)
            assertEquals("/ms", s.pspMemoryStickPath)
            assertEquals("/roms", s.arcadeRomsPath)
            assertEquals("/shaders", s.shaderPath)

            assertEquals(true, s.showPerformanceMonitor)
            assertEquals(false, s.perfShowFps)
            assertEquals(false, s.perfShowFrameTime)
            assertEquals(false, s.perfShowRam)
            assertEquals(false, s.perfShowCore)
            assertEquals(true, s.perfShowShaderFails)
            assertEquals(false, s.perfShowGraph)
            assertEquals(false, s.perfShowCpu)
            assertEquals(false, s.perfShowGpu)
            assertEquals(true, s.perfShowBattery)
            assertEquals(true, s.perfShowThermal)
            assertEquals(true, s.perfShowSystem)
            assertEquals(true, s.perfShowClock)
            assertEquals(true, s.perfHudHorizontal)
            assertEquals("FPS,CLOCK", s.perfHudOrder)
            assertEquals(0.7f, s.perfHudOpacity, 0f)
            assertEquals(1.25f, s.perfOverlayScale, 0f)
        }
    }

    @Test
    fun n64ClampScissorToViRoundTripsAndTogglesBackOff() {
        withStore { store, _ ->
            assertEquals(false, store.settings.first().n64ClampScissorToVi)
            store.setN64ClampScissorToVi(true)
            assertEquals(true, store.settings.first().n64ClampScissorToVi)
            store.setN64ClampScissorToVi(false)
            assertEquals(false, store.settings.first().n64ClampScissorToVi)
        }
    }

    @Test
    fun n64PakRoundTripsEverySelectableValue() {
        withStore { store, _ ->
            // The default is "Auto"; the stored value round-trips for every option.
            assertEquals("Auto", store.settings.first().n64Pak)
            for (pak in listOf("Auto", "None", "Rumble Pak", "Controller Pak")) {
                store.setN64Pak(pak)
                assertEquals(pak, store.settings.first().n64Pak)
            }
        }
    }

    @Test
    fun malformedStoredValuesFallBackAndSettersClamp() {
        withStore { store, dataStore ->
            dataStore.edit { p ->
                p[intPreferencesKey("overscan")] = 7
                p[intPreferencesKey("color_emulation")] = 7
                p[stringPreferencesKey("fast_forward_speed")] = "not a float"
                p[stringPreferencesKey("n64_upscale")] = "huge"
                p[intPreferencesKey("zx_keyboard_opacity")] = 7
                p[SettingsStore.REGION_PREFERENCE] = "A_FUTURE_REGION"
                p[SettingsStore.ASPECT_RATIO_MODE] = "A_FUTURE_MODE"
                p[SettingsStore.GLASS_EFFECTS] = "GLITTER"
                p[SettingsStore.SCREENSAVER_DELAY] = "FOREVER"
                p[SettingsStore.LOG_VERBOSITY] = "LOUD"
                p[SettingsStore.TOUCH_HAPTICS] = "HARD"
                p[intPreferencesKey("touch_opacity")] = 7
                p[stringPreferencesKey("touch_dpad_mode")] = "SIX_WAY"
            }
            val s = store.settings.first()
            assertEquals("wrong-type boolean falls back", false, s.overscan)
            assertEquals("wrong-type boolean falls back", true, s.colorEmulation)
            assertEquals("wrong-type float falls back", 2.0f, s.fastForwardSpeed, 0f)
            assertEquals("wrong-type int falls back", 1, s.n64Upscale)
            assertEquals("wrong-type float falls back", 1.0f, s.zxKeyboardOpacity, 0f)
            assertEquals("unknown enum falls back", RegionPreference.NTSC_U_NTSC_J_PAL, s.regionPreference)
            assertEquals("unknown enum falls back", AspectRatioMode.CORE_PROVIDED, s.aspectRatioMode)
            assertEquals("unknown enum falls back", GlassEffects.FULL, s.glassEffects)
            assertEquals("unknown enum falls back", ScreensaverDelay.OFF, s.screensaverDelay)
            assertEquals("unknown enum falls back", LogLevel.INFO, s.logVerbosity)
            assertEquals("unknown touch enum falls back", HapticLevel.LIGHT, s.touch.haptics)
            assertEquals("wrong-type float falls back", 0.8f, s.touch.opacity, 0f)
            assertEquals("unknown touch enum falls back", DpadMode.EIGHT_WAY, s.touch.dpadMode)

            store.setZxKeyboardOpacity(-1f)
            assertEquals(0.2f, store.settings.first().zxKeyboardOpacity, 0f)
            store.setZxKeyboardOpacity(9f)
            assertEquals(1.0f, store.settings.first().zxKeyboardOpacity, 0f)

            store.setN64RspOverclock(0)
            assertEquals(1, store.settings.first().n64RspOverclock)
            store.setN64RspOverclock(9)
            assertEquals(4, store.settings.first().n64RspOverclock)

            store.updateTouchPrefs {
                it.copy(
                    opacity = -1f,
                    opacityPortrait = 5f,
                    scale = 0.1f,
                    haptics = HapticLevel.STRONG,
                    slideBetweenButtons = false,
                    dpadMode = DpadMode.FOUR_WAY,
                    dpadDiagonal = 9f,
                    analogMode = AnalogMode.FLOATING,
                    analogDeadzone = 9f,
                    analogSensitivity = 0f,
                    showFastForwardButton = true,
                )
            }
            val touch = store.settings.first().touch
            assertEquals(0.1f, touch.opacity, 0f)
            assertEquals(1f, touch.opacityPortrait, 0f)
            assertEquals(0.5f, touch.scale, 0f)
            assertEquals(HapticLevel.STRONG, touch.haptics)
            assertEquals(false, touch.slideBetweenButtons)
            assertEquals(DpadMode.FOUR_WAY, touch.dpadMode)
            assertEquals(1f, touch.dpadDiagonal, 0f)
            assertEquals(AnalogMode.FLOATING, touch.analogMode)
            assertEquals(0.5f, touch.analogDeadzone, 0f)
            assertEquals(0.5f, touch.analogSensitivity, 0f)
            assertEquals(true, touch.showFastForwardButton)
        }
    }

    @Test
    fun inputMappingsInitializeOnceSwapCollisionsAndReset() {
        withStore { store, _ ->
            store.initializeDefaults()
            val initialized = store.settings.first()
            assertEquals(true, initialized.hasDefaultsInitialized)
            assertEquals(24, initialized.inputMappings.size)
            assertEquals("k:19", initialized.inputMappings[1 shl 0])
            assertEquals("a:11:1", initialized.inputMappings[1 shl 24])
            assertNull("bit 16 has no default binding", initialized.inputMappings[1 shl 16])

            // A second initialization must not overwrite the player's own binding.
            store.updateInputMapping(1 shl 0, "k:999")
            store.initializeDefaults()
            assertEquals("k:999", store.settings.first().inputMappings[1 shl 0])

            // Binding a key another button uses swaps the two when the target already had a binding.
            store.updateInputMapping(1 shl 0, "k:20")
            val swapped = store.settings.first().inputMappings
            assertEquals("k:20", swapped[1 shl 0])
            assertEquals("k:999", swapped[1 shl 1])

            // With no binding on the target, the colliding button simply loses the key.
            store.clearInputMapping(1 shl 0)
            assertNull(store.settings.first().inputMappings[1 shl 0])
            store.updateInputMapping(1 shl 0, "k:21")
            val moved = store.settings.first().inputMappings
            assertEquals("k:21", moved[1 shl 0])
            assertNull(moved[1 shl 2])

            store.clearAllMappings()
            val cleared = store.settings.first()
            assertEquals(emptyMap<Int, String>(), cleared.inputMappings)
            assertEquals("clearing keeps initialization marked done", true, cleared.hasDefaultsInitialized)

            store.resetDefaultMapping()
            val reset = store.settings.first()
            assertEquals(24, reset.inputMappings.size)
            assertEquals("k:19", reset.inputMappings[1 shl 0])
            assertEquals(true, reset.hasDefaultsInitialized)
        }
    }

    @Test
    fun scopedControlOverridesAndZxPerGameSettingsPersistAndClear() {
        val n64 = "Nintendo 64"
        val tennis = "Nintendo 64/Mario Tennis (USA).z64"
        val bitA = 1 shl 4
        val bitB = 1 shl 5
        withStore { store, dataStore ->
            store.setScopedMappings(n64, mapOf(bitA to "k:100", bitB to ""))
            store.setScopedMappings(tennis, mapOf(bitA to "k:102"))
            store.setScopedHotkey(n64, HotkeyAction.PAUSE, listOf(listOf(101, 96)))
            store.setScopedHotkey(tennis, HotkeyAction.PAUSE, emptyList())
            store.setZxControlScheme("ZX Spectrum", 1)
            store.setZxControlScheme("ZX Spectrum/Manic Miner.z80", 2)
            store.setZxKeyBinding("ZX Spectrum", "SPACE", 1)
            store.setZxKeyBinding("ZX Spectrum", "SPACE BREAK", 2)

            val raw = dataStore.data.first()
            assertEquals("k:100", raw[stringPreferencesKey("scoped_mapping|$n64|$bitA")])
            assertEquals("", raw[stringPreferencesKey("scoped_mapping|$n64|$bitB")])
            assertEquals("101,96", raw[stringPreferencesKey("scoped_hotkey|$n64|pause")])
        }
        withStore { store, _ ->
            val overrides = store.settings.first().controlOverrides
            assertEquals(mapOf(bitA to "k:100", bitB to ""), overrides.mappings[n64])
            assertEquals(mapOf(bitA to "k:102"), overrides.mappings[tennis])
            assertEquals(listOf(listOf(101, 96)), overrides.hotkeys[n64]?.get(HotkeyAction.PAUSE))
            assertEquals(emptyList<List<Int>>(), overrides.hotkeys[tennis]?.get(HotkeyAction.PAUSE))
            assertTrue(overrides.changesMapping(ControlLevel.Game("Nintendo 64", "Mario Tennis (USA).z64"), bitA))

            val s = store.settings.first()
            assertEquals(1, s.zxControlScheme["ZX Spectrum"])
            assertEquals(2, s.zxControlScheme["ZX Spectrum/Manic Miner.z80"])
            val binds = s.zxKeyBindings.getValue("ZX Spectrum")
            assertEquals(1, binds["SPACE"])
            assertEquals("labels with spaces are kept whole", 2, binds["SPACE BREAK"])

            // Inheriting again removes the game's mapping and hotkey without touching the console's.
            store.setScopedMappings(tennis, mapOf(bitA to null))
            store.setScopedHotkey(tennis, HotkeyAction.PAUSE, null)
            store.clearScopedMappings(n64)
            store.clearScopedHotkeys(n64)
            val after = store.settings.first()
            assertEquals(emptyMap<String, Map<Int, String>>(), after.controlOverrides.mappings)
            assertEquals(emptyMap<String, Map<String, List<List<Int>>>>(), after.controlOverrides.hotkeys)

            store.setZxKeyBinding("ZX Spectrum", "SPACE", 0)
            val bindsAfter = store.settings.first().zxKeyBindings.getValue("ZX Spectrum")
            assertFalse("bit 0 removes the binding", "SPACE" in bindsAfter)
            assertEquals(2, bindsAfter["SPACE BREAK"])
        }
    }

    @Test
    fun perSystemPathsVisibilityLastDiscAndHudEditsPersist() {
        withStore { store, _ ->
            store.addSystemRomPath("Game Boy", "/roms/gb1")
            store.addSystemRomPath("Game Boy", "/roms/gb2")
            store.removeSystemRomPath("Game Boy", "/roms/gb1")
            store.setSystemFirmwarePath("PlayStation", "/fw/psx")
            store.setSystemVisibility("PlayStation", false)
            store.setSystemVisibility("SNES", true)
            store.setLastDisc("PlayStation/Final Fantasy VII", 2)

            store.savePerfHudEdit(position = "TOP_RIGHT", landscape = true, fractions = "0.2,0.8", size = "320,180", scale = 1.25f)
            store.savePerfHudEdit(position = "TOP_RIGHT", landscape = false, fractions = "0.4,0.6", size = null, scale = 1.1f)
            store.setPerfHudMetrics(HudConfig(fps = false, frameTime = false, graph = true, cpu = true, cpuDetail = false, gpu = false, ram = true, battery = true, thermal = false, system = true, clock = false))

            val s = store.settings.first()
            assertEquals(mapOf("Game Boy" to setOf("/roms/gb2")), s.systemRomPaths)
            assertEquals(mapOf("PlayStation" to "/fw/psx"), s.systemFirmwarePaths)
            assertEquals(setOf("PlayStation"), s.hiddenSystems)
            assertEquals(mapOf("PlayStation/Final Fantasy VII" to 2), s.lastDisc)
            assertEquals("TOP_RIGHT", s.perfHudPosition)
            assertEquals("0.2,0.8", s.perfHudPosLandscape)
            assertEquals("0.4,0.6", s.perfHudPosPortrait)
            assertEquals("320,180", s.perfHudSizeLandscape)
            assertEquals("", s.perfHudSizePortrait)
            assertEquals(1.1f, s.perfOverlayScale, 0f)
            assertEquals(false, s.perfShowFps)
            assertEquals(false, s.perfShowFrameTime)
            assertEquals(true, s.perfShowGraph)
            assertEquals(false, s.perfShowCore)
            assertEquals(false, s.perfShowGpu)
            assertEquals(true, s.perfShowRam)
            assertEquals(true, s.perfShowBattery)
            assertEquals(false, s.perfShowThermal)
            assertEquals(true, s.perfShowSystem)
            assertEquals(false, s.perfShowClock)

            // Choosing a place forgets the dragged position but keeps the per-orientation sizes.
            store.setPerfHudPosition("BOTTOM_LEFT")
            val placed = store.settings.first()
            assertEquals("BOTTOM_LEFT", placed.perfHudPosition)
            assertEquals("", placed.perfHudPosLandscape)
            assertEquals("", placed.perfHudPosPortrait)
            assertEquals("320,180", placed.perfHudSizeLandscape)

            store.clearPerfHudSizes()
            val cleared = store.settings.first()
            assertEquals("", cleared.perfHudSizeLandscape)
            assertEquals("", cleared.perfHudSizePortrait)

            store.removeSystemRomPath("Game Boy", "/roms/gb2")
            store.setSystemVisibility("PlayStation", true)
            val undone = store.settings.first()
            assertFalse("Game Boy" in undone.systemRomPaths)
            assertTrue(undone.hiddenSystems.isEmpty())
        }
    }
}
