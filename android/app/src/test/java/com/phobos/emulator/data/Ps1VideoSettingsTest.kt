package com.phobos.emulator.data

import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.PreferenceDataStoreFactory
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.edit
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
 * PS1-only renderer/internal-resolution settings: Software default, Vulkan opt-in, resolution
 * 1..4 default 1, persistence across restarts, clamping and independence from other systems.
 */
class Ps1VideoSettingsTest {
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
    fun defaultsAreSoftwareAndNativeResolution() {
        val defaults = EmulatorSettings()
        assertEquals("Software", defaults.ps1Renderer)
        assertEquals(1, defaults.ps1InternalResolution)
        assertEquals(Ps1Renderer.SOFTWARE, Ps1Renderer.SOFTWARE)
        assertEquals(Ps1Renderer.VULKAN, Ps1Renderer.VULKAN)
        assertEquals(listOf("Software", "Vulkan"), Ps1Renderer.choices)
        assertEquals(listOf(1, 2, 3, 4), Ps1InternalResolution.choices)
        assertEquals("1x (Native)", Ps1InternalResolution.label(1))
        assertEquals("2x", Ps1InternalResolution.label(2))
        withStore { store, _ ->
            val s = store.current()
            assertEquals("Software", s.ps1Renderer)
            assertEquals(1, s.ps1InternalResolution)
        }
    }

    @Test
    fun rendererAndResolutionRoundTripAcrossRestarts() {
        withStore { store, _ ->
            store.setPs1Renderer("Vulkan")
            store.setPs1InternalResolution(3)
            assertEquals("Vulkan", store.current().ps1Renderer)
            assertEquals(3, store.current().ps1InternalResolution)
        }
        withStore { store, _ ->
            assertEquals("Vulkan", store.current().ps1Renderer)
            assertEquals(3, store.current().ps1InternalResolution)
            store.setPs1Renderer("Software")
            store.setPs1InternalResolution(4)
            assertEquals("Software", store.current().ps1Renderer)
            assertEquals(4, store.current().ps1InternalResolution)
        }
    }

    @Test
    fun settersAndStoredValuesClampAndFallback() {
        withStore { store, dataStore ->
            store.setPs1InternalResolution(0)
            assertEquals(1, store.current().ps1InternalResolution)
            store.setPs1InternalResolution(5)
            assertEquals(4, store.current().ps1InternalResolution)
            store.setPs1InternalResolution(-3)
            assertEquals(1, store.current().ps1InternalResolution)
            store.setPs1Renderer("not-a-renderer")
            assertEquals("Software", store.current().ps1Renderer)
            store.setPs1Renderer("vulkan-lowercase")
            assertEquals("Software", store.current().ps1Renderer)
            dataStore.edit { it[SettingsStore.PS1_RENDERER] = "Vulkan" }
            dataStore.edit { it[SettingsStore.PS1_INTERNAL_RESOLUTION] = 0 }
            assertEquals("Vulkan", store.current().ps1Renderer)
            assertEquals(1, store.current().ps1InternalResolution)
            dataStore.edit { it[SettingsStore.PS1_INTERNAL_RESOLUTION] = 5 }
            assertEquals(4, store.current().ps1InternalResolution)
            dataStore.edit { it[SettingsStore.PS1_RENDERER] = "Bogus" }
            assertEquals("Software", store.current().ps1Renderer)
            assertEquals("Software", Ps1Renderer.normalize(null))
            assertEquals("Vulkan", Ps1Renderer.normalize("vulkan"))
            assertEquals("Software", Ps1Renderer.normalize("VULKAN"))
            assertEquals(1, Ps1InternalResolution.clamp(0))
            assertEquals(4, Ps1InternalResolution.clamp(9))
        }
    }

    @Test
    fun ps1VideoSettingsAreIndependentFromOtherSystemsAndSettings() {
        withStore { store, _ ->
            store.setPs1Renderer("Vulkan")
            store.setPs1InternalResolution(4)
            store.setPs1Recompiler(false)
            store.setPs1RunAhead(2)
            store.setN64Recompiler(false)
            store.setN64Upscale(4)
            store.setPspRenderer(1)
            store.setPspResolution(5)
            val s = store.current()
            assertEquals("Vulkan", s.ps1Renderer)
            assertEquals(4, s.ps1InternalResolution)
            assertFalse(s.ps1Recompiler)
            assertEquals(2, s.ps1RunAhead)
            assertFalse(s.n64Recompiler)
            assertEquals(4, s.n64Upscale)
            assertEquals(1, s.pspRenderer)
            assertEquals(5, s.pspResolution)
            assertTrue(s.ps1Renderer == Ps1Renderer.VULKAN)
        }
    }
}
