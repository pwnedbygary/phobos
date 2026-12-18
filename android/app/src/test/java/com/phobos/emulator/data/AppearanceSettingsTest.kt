package com.phobos.emulator.data

import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.PreferenceDataStoreFactory
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.booleanPreferencesKey
import androidx.datastore.preferences.core.edit
import androidx.datastore.preferences.core.stringPreferencesKey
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

class AppearanceSettingsTest {
    @get:Rule
    val folder = TemporaryFolder()

    /** The settings file opened as the app opens it; [use] runs with it open, and it's closed after. */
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
    fun aRemovedPixelSceneReadsAsTheClosestKeptOne() {
        val expected = mapOf(
            "SPACE" to PixelBackdropScene.SAKURA_NIGHT,
            "CASTLE" to PixelBackdropScene.SAKURA_NIGHT,
            "UNDERWATER" to PixelBackdropScene.SAKURA_DAY,
            "SAKURA" to PixelBackdropScene.SAKURA_NIGHT,
            "A_LATER_SCENE" to PixelBackdropScene.SAKURA_CYCLE,
        )
        withStore { store, dataStore ->
            assertEquals("the default", PixelBackdropScene.SAKURA_CYCLE, store.settings.first().pixelBackdrop)
            for ((stored, scene) in expected) {
                dataStore.edit { it[SettingsStore.PIXEL_BACKDROP] = stored }
                assertEquals(stored, scene, store.settings.first().pixelBackdrop)
            }
        }
    }

    @Test
    fun aScreensaverOnARemovedPixelSceneShowsTheClosestKeptOne() {
        val expected = mapOf(
            "PIXEL_SPACE" to CatalogBackdrop.PIXEL_SAKURA_NIGHT,
            "PIXEL_CASTLE" to CatalogBackdrop.PIXEL_SAKURA_NIGHT,
            "PIXEL_UNDERWATER" to CatalogBackdrop.PIXEL_SAKURA_DAY,
            "PIXEL_SAKURA" to CatalogBackdrop.PIXEL_SAKURA,
            "SPACE" to CatalogBackdrop.MATCH_APP,
            "A_LATER_BACKDROP" to CatalogBackdrop.MATCH_APP,
        )
        withStore { store, dataStore ->
            assertEquals("the default", CatalogBackdrop.MATCH_APP, store.settings.first().screensaverBackdrop)
            for ((stored, backdrop) in expected) {
                dataStore.edit { it[SettingsStore.SCREENSAVER_BACKDROP] = stored }
                assertEquals(stored, backdrop, store.settings.first().screensaverBackdrop)
            }
        }
    }

    @Test
    fun aRemovedIconPackReadsAsSystematic() {
        val expected = mapOf(
            "PHOBOS" to PlatformIconPack.SYSTEMATIC,
            "PIXEL" to PlatformIconPack.SYSTEMATIC,
            "MANGA" to PlatformIconPack.SYSTEMATIC,
            "SYSTEMATIC" to PlatformIconPack.SYSTEMATIC,
            "MATCH_STYLE" to PlatformIconPack.MATCH_STYLE,
        )
        withStore { store, dataStore ->
            assertEquals("the default", PlatformIconPack.SYSTEMATIC, store.settings.first().platformIconPack)
            for ((stored, pack) in expected) {
                dataStore.edit { it[SettingsStore.PLATFORM_ICON_PACK] = stored }
                assertEquals(stored, pack, store.settings.first().platformIconPack)
            }
            store.setPlatformIconPack(PlatformIconPack.MATCH_STYLE)
            assertEquals(PlatformIconPack.MATCH_STYLE, store.settings.first().platformIconPack)
            store.setPlatformIconPack(PlatformIconPack.SYSTEMATIC)
            assertEquals(PlatformIconPack.SYSTEMATIC, store.settings.first().platformIconPack)
        }
        val desc = PlatformIconPack.SYSTEMATIC.description.lowercase()
        assertTrue("Systematic description mentions original colors", "original colors" in desc)
        assertTrue("Systematic description mentions regardless of theme", "regardless of theme" in desc)
        assertFalse("Systematic description does not mention recoloring", "recolored" in desc)
    }

    @Test
    fun consoleDioramasDefaultsTrueAndStaysIndependentOfCarts() {
        withStore { store, _ ->
            val initial = store.settings.first()
            assertTrue("consoleDioramas defaults to true", initial.consoleDioramas)
            assertTrue("carts defaults to true", initial.carts)

            store.setConsoleDioramas(false)
            val afterDioramaOff = store.settings.first()
            assertFalse(afterDioramaOff.consoleDioramas)
            assertTrue("disabling consoleDioramas leaves carts enabled", afterDioramaOff.carts)

            store.setConsoleDioramas(true)
            store.setCarts(false)
            val afterCartsOff = store.settings.first()
            assertTrue("disabling carts leaves consoleDioramas enabled", afterCartsOff.consoleDioramas)
            assertFalse(afterCartsOff.carts)

            store.setConsoleDioramas(false)
            val afterBothOff = store.settings.first()
            assertFalse(afterBothOff.consoleDioramas)
            assertFalse(afterBothOff.carts)
        }
    }

    @Test
    fun aStoredSplashPageReadsAsTheMagazineCover() {
        val scenes = mapOf(
            "SPLASH" to MangaBackdropScene.COVER,
            "COVER" to MangaBackdropScene.COVER,
            "TRUCK" to MangaBackdropScene.TRUCK,
            "A_LATER_SCENE" to MangaBackdropScene.TONE,
        )
        val screensaver = mapOf(
            "MANGA_SPLASH" to CatalogBackdrop.MANGA_COVER,
            "MANGA_TRUCK" to CatalogBackdrop.MANGA_TRUCK,
            "MANGA_A_LATER_SCENE" to CatalogBackdrop.MATCH_APP,
        )
        withStore { store, dataStore ->
            assertEquals("the default", MangaBackdropScene.TONE, store.settings.first().mangaBackdrop)
            for ((stored, scene) in scenes) {
                dataStore.edit { it[SettingsStore.MANGA_BACKDROP] = stored }
                assertEquals(stored, scene, store.settings.first().mangaBackdrop)
            }
            for ((stored, backdrop) in screensaver) {
                dataStore.edit { it[SettingsStore.SCREENSAVER_BACKDROP] = stored }
                assertEquals(stored, backdrop, store.settings.first().screensaverBackdrop)
            }
        }
    }

    @Test
    fun everyKeptSceneAndScreensaverBackdropKeepsItsValueAcrossStarts() {
        for (scene in PixelBackdropScene.entries) {
            withStore { store, _ -> store.setPixelBackdrop(scene) }
            withStore { store, _ -> assertEquals(scene, store.settings.first().pixelBackdrop) }
        }
        for (scene in MangaBackdropScene.entries) {
            withStore { store, _ -> store.setMangaBackdrop(scene) }
            withStore { store, _ -> assertEquals(scene, store.settings.first().mangaBackdrop) }
        }
        for (backdrop in CatalogBackdrop.entries) {
            withStore { store, _ -> store.setScreensaverBackdrop(backdrop) }
            withStore { store, _ -> assertEquals(backdrop, store.settings.first().screensaverBackdrop) }
        }
    }

    @Test
    fun aRemovedThemeReadsAsPhobosAndIsRewrittenAsIt() {
        // Under the name the settings file has kept the theme by: a rename would lose everyone's choice.
        val theme = stringPreferencesKey("ui_theme")
        val expected = mapOf(
            "system" to "phobos",
            "catppuccin_mocha" to "catppuccin_mocha",
            "one_light" to "phobos",
            "phobos" to "phobos",
            "dracula" to "dracula",
            "rose_pine_dawn" to "rose_pine_dawn",
        )
        withStore { store, dataStore ->
            assertEquals("the default", "phobos", store.settings.first().themeId)
            store.rewriteRemovedTheme()
            assertEquals("nothing stored, nothing written", null, dataStore.data.first()[theme])
            for ((stored, shown) in expected) {
                dataStore.edit { it[theme] = stored }
                assertEquals(stored, shown, store.settings.first().themeId)
                store.rewriteRemovedTheme()
                assertEquals(stored, shown, dataStore.data.first()[theme])
            }
        }
    }

    @Test
    fun aRemovedUiEffectReadsAsNone() {
        val removed = listOf("CARTOUCHE", "CARTRIDGE", "CRT", "RPG", "MANGA", "FUTURE_STYLE")
        val kept = mapOf(
            "NONE" to UiEffects.NONE,
            "RETROWAVE" to UiEffects.RETROWAVE,
            "PIXEL_ART" to UiEffects.PIXEL_ART,
            "XMB" to UiEffects.XMB,
        )
        withStore { store, dataStore ->
            assertEquals("the default", UiEffects.NONE, store.settings.first().uiEffects)
            for (stored in removed) {
                dataStore.edit { it[SettingsStore.UI_EFFECTS] = stored }
                assertEquals(stored, UiEffects.NONE, store.settings.first().uiEffects)
            }
            for ((stored, effect) in kept) {
                dataStore.edit { it[SettingsStore.UI_EFFECTS] = stored }
                assertEquals(stored, effect, store.settings.first().uiEffects)
            }
        }
    }

    @Test
    fun theIntroPlaysUntilItsTurnedOffAndStaysOffAcrossStarts() {
        withStore { store, dataStore ->
            assertTrue("on by default", store.settings.first().introAnimation)
            store.setIntroAnimation(false)
            assertFalse(store.settings.first().introAnimation)
            // Under the name the settings file has kept it by since the switch came: a rename would lose it.
            assertEquals(false, dataStore.data.first()[booleanPreferencesKey("intro_animation")])
        }
        withStore { store, _ -> assertFalse("off across a start", store.settings.first().introAnimation) }
        withStore { store, _ -> store.setIntroAnimation(true) }
        withStore { store, _ -> assertTrue(store.settings.first().introAnimation) }
    }

    @Test
    fun gameTitleDisplayDefaultsToEnglishAndPersistsAcrossStarts() {
        withStore { store, dataStore ->
            assertEquals(GameTitleDisplay.ENGLISH, store.settings.first().gameTitleDisplay)
            dataStore.edit { it[SettingsStore.GAME_TITLE_DISPLAY] = "UNKNOWN_MODE" }
            assertEquals(GameTitleDisplay.ENGLISH, store.settings.first().gameTitleDisplay)
            store.setGameTitleDisplay(GameTitleDisplay.UNTRANSLATED)
            assertEquals(GameTitleDisplay.UNTRANSLATED, store.settings.first().gameTitleDisplay)
            assertEquals("UNTRANSLATED", dataStore.data.first()[stringPreferencesKey("game_title_display")])
        }
        withStore { store, _ ->
            assertEquals(GameTitleDisplay.UNTRANSLATED, store.settings.first().gameTitleDisplay)
            store.setGameTitleDisplay(GameTitleDisplay.FILENAME)
        }
        withStore { store, _ ->
            assertEquals(GameTitleDisplay.FILENAME, store.settings.first().gameTitleDisplay)
        }
    }

    @Test
    fun gameMediaDisplayMigratesLegacyCartsAndPersistsAcrossStarts() {
        withStore { store, dataStore ->
            assertEquals(GameMediaDisplay.CARTS_3D, store.settings.first().gameMediaDisplay)
            assertTrue(store.settings.first().carts)

            // Legacy CARTS=false without GAME_MEDIA_DISPLAY migrates to BOX_ART_2D
            dataStore.edit {
                it.remove(SettingsStore.GAME_MEDIA_DISPLAY)
                it[SettingsStore.CARTS] = false
            }
            assertEquals(GameMediaDisplay.BOX_ART_2D, store.settings.first().gameMediaDisplay)
            assertFalse(store.settings.first().carts)

            // Unknown stored GAME_MEDIA_DISPLAY falls back to legacy CARTS
            dataStore.edit {
                it[SettingsStore.GAME_MEDIA_DISPLAY] = "UNKNOWN_MODE"
                it[SettingsStore.CARTS] = true
            }
            assertEquals(GameMediaDisplay.CARTS_3D, store.settings.first().gameMediaDisplay)

            store.setGameMediaDisplay(GameMediaDisplay.BOXES_3D)
            assertEquals(GameMediaDisplay.BOXES_3D, store.settings.first().gameMediaDisplay)
            assertTrue(store.settings.first().carts)
            assertEquals("BOXES_3D", dataStore.data.first()[stringPreferencesKey("game_media_display")])
        }
        withStore { store, _ ->
            assertEquals(GameMediaDisplay.BOXES_3D, store.settings.first().gameMediaDisplay)
            store.setGameMediaDisplay(GameMediaDisplay.BOX_ART_2D)
        }
        withStore { store, _ ->
            assertEquals(GameMediaDisplay.BOX_ART_2D, store.settings.first().gameMediaDisplay)
            assertFalse(store.settings.first().carts)
        }
    }

    @Test
    fun dioramasPresetsMatchAllFiveCombinationsAndPersistAtomically() {
        assertEquals(5, DioramasPreset.entries.size)
        assertEquals(DioramasPreset.FULL_3D, DioramasPreset.match(true, GameMediaDisplay.CARTS_3D))
        assertEquals(DioramasPreset.DIORAMA_AND_BOXES_3D, DioramasPreset.match(true, GameMediaDisplay.BOXES_3D))
        assertEquals(DioramasPreset.DIORAMA_AND_2D_ART, DioramasPreset.match(true, GameMediaDisplay.BOX_ART_2D))
        assertEquals(DioramasPreset.ICONS_AND_CARTS_3D, DioramasPreset.match(false, GameMediaDisplay.CARTS_3D))
        assertEquals(DioramasPreset.ALL_2D, DioramasPreset.match(false, GameMediaDisplay.BOX_ART_2D))
        assertNull("2D console icons with 3D game boxes has no preset", DioramasPreset.match(false, GameMediaDisplay.BOXES_3D))

        withStore { store, dataStore ->
            store.setArtDownload(false)
            store.setArtExtras(false)
            for (preset in DioramasPreset.entries) {
                store.applyDioramasPreset(preset)
                val saved = store.settings.first()
                assertEquals(preset.consoleDioramas, saved.consoleDioramas)
                assertEquals(preset.gameMediaDisplay, saved.gameMediaDisplay)
                assertEquals(preset.gameMediaDisplay != GameMediaDisplay.BOX_ART_2D, saved.carts)
                assertEquals(preset, DioramasPreset.match(saved.consoleDioramas, saved.gameMediaDisplay))
                assertFalse("preset leaves artDownload alone", saved.artDownload)
                assertFalse("preset leaves artExtras alone", saved.artExtras)
                val raw = dataStore.data.first()
                assertEquals(preset.consoleDioramas, raw[SettingsStore.CONSOLE_DIORAMAS])
                assertEquals(preset.gameMediaDisplay.name, raw[SettingsStore.GAME_MEDIA_DISPLAY])
                assertEquals(preset.gameMediaDisplay != GameMediaDisplay.BOX_ART_2D, raw[SettingsStore.CARTS])
            }
        }
    }

    @Test
    fun xmbToneMotionDefaultsToTransitioningAndPersistsAcrossStarts() {
        assertEquals("Slowly transition", XmbToneMotion.TRANSITIONING.label)
        assertEquals("Static", XmbToneMotion.STATIC.label)
        withStore { store, dataStore ->
            assertEquals("the default", XmbToneMotion.TRANSITIONING, store.settings.first().xmbToneMotion)
            dataStore.edit { it[SettingsStore.XMB_TONE_MOTION] = "SOME_FUTURE_MOTION" }
            assertEquals("unknown stored value", XmbToneMotion.TRANSITIONING, store.settings.first().xmbToneMotion)
            store.setXmbToneMotion(XmbToneMotion.STATIC)
            assertEquals(XmbToneMotion.STATIC, store.settings.first().xmbToneMotion)
            assertEquals("STATIC", dataStore.data.first()[stringPreferencesKey("xmb_tone_motion")])
        }
        withStore { store, _ ->
            assertEquals("persisted across starts", XmbToneMotion.STATIC, store.settings.first().xmbToneMotion)
            store.setXmbToneMotion(XmbToneMotion.TRANSITIONING)
        }
        withStore { store, _ ->
            assertEquals(XmbToneMotion.TRANSITIONING, store.settings.first().xmbToneMotion)
        }
    }
}
