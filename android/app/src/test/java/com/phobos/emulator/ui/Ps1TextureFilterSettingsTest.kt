package com.phobos.emulator.ui

import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.PreferenceDataStoreFactory
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.edit
import com.phobos.emulator.data.EmulatorSettings
import com.phobos.emulator.data.SettingsStore
import com.phobos.emulator.util.Ps1Anisotropy
import com.phobos.emulator.util.Ps1Presentation
import com.phobos.emulator.util.Ps1Renderer
import com.phobos.emulator.util.Ps1Surface
import com.phobos.emulator.util.Ps1SurfaceEpochController
import com.phobos.emulator.util.Ps1SurfaceEpochTracker
import com.phobos.emulator.util.Ps1TextureFilter
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

/**
 * Track 7: PS1 optional texture filtering / anisotropic filtering preferences, gating, UI
 * visibility and surface-epoch independence (no SurfaceView recreation on filter changes).
 */
class Ps1TextureFilterSettingsTest {
    @get:Rule
    val folder = TemporaryFolder()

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

    private suspend fun SettingsStore.current() = settings.first()

    @Test
    fun defaultsAreNearestAndOff() {
        val defaults = EmulatorSettings()
        assertEquals(Ps1TextureFilter.NEAREST, defaults.ps1TextureFilter)
        assertEquals(Ps1Anisotropy.OFF, defaults.ps1Anisotropy)
        assertEquals(listOf("Nearest", "Bilinear", "Bilinear (3D Only)"), Ps1TextureFilter.choices)
        assertEquals("Nearest (Exact)", Ps1TextureFilter.label(Ps1TextureFilter.NEAREST))
        assertEquals("Bilinear", Ps1TextureFilter.label(Ps1TextureFilter.BILINEAR))
        assertEquals("Bilinear (3D Only)", Ps1TextureFilter.label(Ps1TextureFilter.BILINEAR_3D))
        assertEquals(0, Ps1TextureFilter.coreValue(Ps1TextureFilter.NEAREST))
        assertEquals(1, Ps1TextureFilter.coreValue(Ps1TextureFilter.BILINEAR))
        assertEquals(2, Ps1TextureFilter.coreValue(Ps1TextureFilter.BILINEAR_3D))
        assertEquals(listOf(0, 2, 4, 8, 16), Ps1Anisotropy.choices)
        assertEquals("Off", Ps1Anisotropy.label(0))
        assertEquals("2x", Ps1Anisotropy.label(2))
        assertEquals("4x", Ps1Anisotropy.label(4))
        assertEquals("8x", Ps1Anisotropy.label(8))
        assertEquals("16x", Ps1Anisotropy.label(16))
        withStore { store, _ ->
            val s = store.current()
            assertEquals(Ps1TextureFilter.NEAREST, s.ps1TextureFilter)
            assertEquals(0, s.ps1Anisotropy)
        }
    }

    @Test
    fun filteringAndAnisotropyRoundTripAcrossRestartsAndKeepPeers() {
        withStore { store, _ ->
            store.setPs1TextureFilter(Ps1TextureFilter.BILINEAR_3D)
            store.setPs1Anisotropy(8)
            assertEquals(Ps1TextureFilter.BILINEAR_3D, store.current().ps1TextureFilter)
            assertEquals(8, store.current().ps1Anisotropy)
        }
        withStore { store, _ ->
            val saved = store.current()
            assertEquals(Ps1TextureFilter.BILINEAR_3D, saved.ps1TextureFilter)
            assertEquals(8, saved.ps1Anisotropy)
            //The persisted anisotropy cap survives toggling back to Nearest, while effective() reports Off.
            store.setPs1TextureFilter(Ps1TextureFilter.NEAREST)
            val nearest = store.current()
            assertEquals(Ps1TextureFilter.NEAREST, nearest.ps1TextureFilter)
            assertEquals(8, nearest.ps1Anisotropy)
            assertEquals(0, Ps1Anisotropy.effective(nearest.ps1TextureFilter, nearest.ps1Anisotropy))
            store.setPs1TextureFilter(Ps1TextureFilter.BILINEAR)
            assertEquals(8, Ps1Anisotropy.effective(store.current().ps1TextureFilter, store.current().ps1Anisotropy))
            store.setPs1Renderer(Ps1Renderer.VULKAN)
            store.setPs1InternalResolution(4)
            store.setPs1Recompiler(false)
            store.setPs1RunAhead(1)
            val peers = store.current()
            assertEquals(Ps1Renderer.VULKAN, peers.ps1Renderer)
            assertEquals(4, peers.ps1InternalResolution)
            assertFalse(peers.ps1Recompiler)
            assertEquals(1, peers.ps1RunAhead)
            assertEquals(Ps1TextureFilter.BILINEAR, peers.ps1TextureFilter)
            assertEquals(8, peers.ps1Anisotropy)
        }
    }

    @Test
    fun invalidValuesNormalizeSafely() {
        assertEquals(Ps1TextureFilter.NEAREST, Ps1TextureFilter.normalize(null))
        assertEquals(Ps1TextureFilter.NEAREST, Ps1TextureFilter.normalize(""))
        assertEquals(Ps1TextureFilter.NEAREST, Ps1TextureFilter.normalize("Nearest"))
        assertEquals(Ps1TextureFilter.NEAREST, Ps1TextureFilter.normalize("bogus"))
        assertEquals(Ps1TextureFilter.NEAREST, Ps1TextureFilter.normalize("0"))
        assertEquals(Ps1TextureFilter.BILINEAR, Ps1TextureFilter.normalize("bilinear"))
        assertEquals(Ps1TextureFilter.BILINEAR, Ps1TextureFilter.normalize("1"))
        assertEquals(Ps1TextureFilter.BILINEAR_3D, Ps1TextureFilter.normalize("bilinear3d"))
        assertEquals(Ps1TextureFilter.BILINEAR_3D, Ps1TextureFilter.normalize("2"))
        assertEquals(Ps1TextureFilter.NEAREST, Ps1TextureFilter.normalize("Vulkan"))
        assertEquals(Ps1Anisotropy.OFF, Ps1Anisotropy.normalize(-4))
        assertEquals(Ps1Anisotropy.OFF, Ps1Anisotropy.normalize(1))
        assertEquals(Ps1Anisotropy.OFF, Ps1Anisotropy.normalize(3))
        assertEquals(Ps1Anisotropy.OFF, Ps1Anisotropy.normalize(99))
        assertEquals(2, Ps1Anisotropy.normalize(2))
        assertEquals(4, Ps1Anisotropy.normalize(4))
        assertEquals(8, Ps1Anisotropy.normalize(8))
        assertEquals(16, Ps1Anisotropy.normalize(16))
        withStore { store, dataStore ->
            dataStore.edit { it[SettingsStore.PS1_TEXTURE_FILTER] = "not-a-filter" }
            dataStore.edit { it[SettingsStore.PS1_ANISOTROPY] = 7 }
            assertEquals(Ps1TextureFilter.NEAREST, store.current().ps1TextureFilter)
            assertEquals(0, store.current().ps1Anisotropy)
            store.setPs1TextureFilter("invalid")
            store.setPs1Anisotropy(9)
            assertEquals(Ps1TextureFilter.NEAREST, store.current().ps1TextureFilter)
            assertEquals(0, store.current().ps1Anisotropy)
        }
    }

    @Test
    fun effectiveAndEnabledGating() {
        assertEquals(0, Ps1Anisotropy.effective(Ps1TextureFilter.NEAREST, 16))
        assertEquals(0, Ps1Anisotropy.effective("invalid", 8))
        assertEquals(2, Ps1Anisotropy.effective(Ps1TextureFilter.BILINEAR, 2))
        assertEquals(16, Ps1Anisotropy.effective(Ps1TextureFilter.BILINEAR_3D, 16))
        assertEquals(0, Ps1Anisotropy.effective(Ps1TextureFilter.BILINEAR, 0))
        assertFalse(Ps1Anisotropy.enabled(Ps1Renderer.SOFTWARE, Ps1TextureFilter.BILINEAR))
        assertFalse(Ps1Anisotropy.enabled("invalid", Ps1TextureFilter.BILINEAR))
        assertFalse(Ps1Anisotropy.enabled(Ps1Renderer.VULKAN, Ps1TextureFilter.NEAREST))
        assertTrue(Ps1Anisotropy.enabled(Ps1Renderer.VULKAN, Ps1TextureFilter.BILINEAR))
        assertTrue(Ps1Anisotropy.enabled(Ps1Renderer.VULKAN, Ps1TextureFilter.BILINEAR_3D))
        assertFalse(ps1PreLaunchFilteringEnabled(Ps1Renderer.SOFTWARE))
        assertTrue(ps1PreLaunchFilteringEnabled(Ps1Renderer.VULKAN))
        assertFalse(ps1PreLaunchAnisotropyEnabled(Ps1Renderer.SOFTWARE, Ps1TextureFilter.BILINEAR))
        assertFalse(ps1PreLaunchAnisotropyEnabled(Ps1Renderer.VULKAN, Ps1TextureFilter.NEAREST))
        assertTrue(ps1PreLaunchAnisotropyEnabled(Ps1Renderer.VULKAN, Ps1TextureFilter.BILINEAR))
        assertTrue(ps1PreLaunchAnisotropyEnabled(Ps1Renderer.VULKAN, Ps1TextureFilter.BILINEAR_3D))
    }

    @Test
    fun ps1OnlyUiGatingExcludesOtherSystems() {
        assertTrue(showPs1VideoSettings("PlayStation"))
        val others = listOf(
            "PlayStation Portable", "Nintendo 64", "Nintendo 64DD", "SNES", "Super Famicom",
            "Game Boy", "Game Boy Color", "Game Boy Advance", "Mega Drive", "Mega CD",
            "Neo Geo", "Neo Geo CD", "PC Engine", "PC Engine CD", "MSX", "MSX2",
            "ZX Spectrum", "WonderSwan", "Atari 2600", "Arcade", "Sony PlayStation", "",
        )
        for (system in others) {
            assertFalse("must not show PS1 texture filtering for '$system'", showPs1VideoSettings(system))
        }
    }

    @Test
    fun filterAndAnisotropyChangesNeverBumpSurfaceEpoch() {
        val tracker = Ps1SurfaceEpochTracker()
        assertFalse(tracker.update(true, "PlayStation", Ps1Renderer.VULKAN, 0))
        assertEquals(0, tracker.epoch)
        for (filter in Ps1TextureFilter.choices) {
            for (aniso in Ps1Anisotropy.choices) {
                val effective = Ps1Anisotropy.effective(filter, aniso)
                assertTrue(effective == 0 || effective in Ps1Anisotropy.choices)
                //Filtering/aniso never alter the CPU/Vulkan presentation API or the surface epoch.
                assertEquals(Ps1Presentation.VULKAN,
                    Ps1Surface.presentation(true, "PlayStation", Ps1Renderer.VULKAN, 0))
                assertFalse(tracker.update(true, "PlayStation", Ps1Renderer.VULKAN, 0))
                assertEquals(0, tracker.epoch)
            }
        }
        val controller = Ps1SurfaceEpochController()
        controller.syncRequested(Ps1Renderer.VULKAN, 0)
        controller.setLoaded(true, "PlayStation")
        assertEquals(0, controller.epoch)
        //Peers stay untouched and the epoch stays 0 while switching renderer/runahead back and forth;
        //there is no filtering/aniso transition input to the surface controller at all.
        controller.updateRenderer(Ps1Renderer.VULKAN)
        assertEquals(0, controller.epoch)
        controller.updateRenderer(Ps1Renderer.SOFTWARE)
        assertEquals(1, controller.epoch)
        controller.updateRenderer(Ps1Renderer.VULKAN)
        assertEquals(2, controller.epoch)
    }
}
