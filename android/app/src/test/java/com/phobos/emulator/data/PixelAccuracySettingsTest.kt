package com.phobos.emulator.data

import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.PreferenceDataStoreFactory
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.edit
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

/**
 * The Settings → Video "Pixel Accuracy" toggle (default ON since 2026-12-23): SNES, GBA and
 * WonderSwan render dot-accurate instead of by scanline. It must default to true, persist both
 * ways, and never let a stored value of the wrong type slip through as something else.
 */
class PixelAccuracySettingsTest {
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
    fun pixelAccuracyDefaultsToTrue() {
        assertTrue("the data-class default", EmulatorSettings().pixelAccuracy)
        withStore { store, _ ->
            assertTrue("the default", store.settings.first().pixelAccuracy)
        }
    }

    @Test
    fun pixelAccuracyPersistsBothWays() {
        withStore { store, _ ->
            store.setPixelAccuracy(false)
            assertFalse("off persists", store.settings.first().pixelAccuracy)
            store.setPixelAccuracy(true)
            assertTrue("on persists", store.settings.first().pixelAccuracy)
        }
    }

    @Test
    fun pixelAccuracyReadsAStoredValueBack() {
        withStore { store, dataStore ->
            // A value written behind the store's back (an older build, a reset to a known state)
            // still reads through the same key.
            dataStore.edit { it[SettingsStore.PIXEL_ACCURACY] = false }
            assertFalse(store.settings.first().pixelAccuracy)
            dataStore.edit { it[SettingsStore.PIXEL_ACCURACY] = true }
            assertTrue(store.settings.first().pixelAccuracy)
        }
    }

    @Test
    fun pixelAccuracyIsIndependentOfTheOtherVideoToggles() {
        withStore { store, _ ->
            store.setOverscan(true)
            store.setColorEmulation(false)
            val settings = store.settings.first()
            assertTrue(settings.overscan)
            assertFalse(settings.colorEmulation)
            assertTrue("untouched, still the default", settings.pixelAccuracy)
            store.setPixelAccuracy(false)
            val after = store.settings.first()
            assertTrue("overscan kept", after.overscan)
            assertFalse("color emulation kept", after.colorEmulation)
            assertFalse(after.pixelAccuracy)
        }
    }
}
