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
 * The global Settings → Video "Low-Latency High Refresh" toggle (default ON): high-refresh displays keep
 * an integer multiple of clean-multiple games like 60 Hz to cut Android compositor latency, while off
 * downshifts to 60 Hz for battery savings. It must default to true, persist both ways, and stay independent
 * of the other video toggles.
 */
class LowLatencyHighRefreshSettingsTest {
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
    fun lowLatencyHighRefreshDefaultsToTrue() {
        assertTrue("the data-class default", EmulatorSettings().lowLatencyHighRefresh)
        withStore { store, _ ->
            assertTrue("the default", store.settings.first().lowLatencyHighRefresh)
        }
    }

    @Test
    fun lowLatencyHighRefreshPersistsBothWays() {
        withStore { store, _ ->
            store.setLowLatencyHighRefresh(false)
            assertFalse("off persists", store.settings.first().lowLatencyHighRefresh)
            store.setLowLatencyHighRefresh(true)
            assertTrue("on persists", store.settings.first().lowLatencyHighRefresh)
        }
    }

    @Test
    fun lowLatencyHighRefreshReadsAStoredValueBack() {
        withStore { store, dataStore ->
            // A value written behind the store's back (an older build, a reset to a known state) still
            // reads through the same key, and a missing key falls back to the default ON.
            dataStore.edit { it[SettingsStore.LOW_LATENCY_HIGH_REFRESH] = false }
            assertFalse(store.settings.first().lowLatencyHighRefresh)
            dataStore.edit { it[SettingsStore.LOW_LATENCY_HIGH_REFRESH] = true }
            assertTrue(store.settings.first().lowLatencyHighRefresh)
            dataStore.edit { it.remove(SettingsStore.LOW_LATENCY_HIGH_REFRESH) }
            assertTrue("removed key defaults on", store.settings.first().lowLatencyHighRefresh)
        }
    }

    @Test
    fun lowLatencyHighRefreshIsIndependentOfTheOtherVideoToggles() {
        withStore { store, _ ->
            store.setOverscan(true)
            store.setColorEmulation(false)
            store.setPixelAccuracy(false)
            val settings = store.settings.first()
            assertTrue(settings.overscan)
            assertFalse(settings.colorEmulation)
            assertFalse(settings.pixelAccuracy)
            assertTrue("untouched, still the default", settings.lowLatencyHighRefresh)
            store.setLowLatencyHighRefresh(false)
            val after = store.settings.first()
            assertTrue("overscan kept", after.overscan)
            assertFalse("color emulation kept", after.colorEmulation)
            assertFalse("pixel accuracy kept", after.pixelAccuracy)
            assertFalse(after.lowLatencyHighRefresh)
        }
    }
}
