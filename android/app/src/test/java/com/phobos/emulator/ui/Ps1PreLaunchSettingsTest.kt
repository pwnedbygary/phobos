package com.phobos.emulator.ui

import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.PreferenceDataStoreFactory
import androidx.datastore.preferences.core.Preferences
import com.phobos.emulator.data.SettingsStore
import com.phobos.emulator.util.Ps1InternalResolution
import com.phobos.emulator.util.Ps1Renderer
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
 * Track 6: pre-launch Settings -> Emulation PlayStation Renderer / Internal Resolution controls
 * share the persisted PS1 video preferences, and Internal Resolution is enabled only for Vulkan.
 */
class Ps1PreLaunchSettingsTest {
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
    fun preLaunchVisibilityIsPlayStationVulkanOnly() {
        assertTrue(ps1PreLaunchResolutionEnabled(Ps1Renderer.VULKAN))
        assertTrue(ps1PreLaunchResolutionEnabled("vulkan"))
        assertFalse(ps1PreLaunchResolutionEnabled(Ps1Renderer.SOFTWARE))
        assertFalse(ps1PreLaunchResolutionEnabled("invalid"))
        assertEquals(listOf("Software", "Vulkan"), Ps1Renderer.choices)
        assertEquals("Software (exact)", Ps1Renderer.label(Ps1Renderer.SOFTWARE))
        assertEquals("Vulkan", Ps1Renderer.label(Ps1Renderer.VULKAN))
        assertEquals(listOf(1, 2, 3, 4), Ps1InternalResolution.choices)
        assertEquals("1x (Native)", Ps1InternalResolution.label(1))
        assertEquals("4x", Ps1InternalResolution.label(4))
    }

    @Test
    fun preLaunchSettingsPersistInTheSameStoreAcrossRestarts() {
        withStore { store, _ ->
            val defaults = store.current()
            assertEquals(Ps1Renderer.SOFTWARE, defaults.ps1Renderer)
            assertEquals(1, defaults.ps1InternalResolution)
            assertFalse(ps1PreLaunchResolutionEnabled(defaults.ps1Renderer))
            store.setPs1Renderer(Ps1Renderer.VULKAN)
            store.setPs1InternalResolution(3)
        }
        withStore { store, _ ->
            val saved = store.current()
            assertEquals(Ps1Renderer.VULKAN, saved.ps1Renderer)
            assertEquals(3, saved.ps1InternalResolution)
            assertTrue(ps1PreLaunchResolutionEnabled(saved.ps1Renderer))
            store.setPs1Renderer(Ps1Renderer.SOFTWARE)
            store.setPs1InternalResolution(4)
            val changed = store.current()
            assertEquals(Ps1Renderer.SOFTWARE, changed.ps1Renderer)
            assertEquals(4, changed.ps1InternalResolution)
            assertFalse(ps1PreLaunchResolutionEnabled(changed.ps1Renderer))
        }
    }
}
