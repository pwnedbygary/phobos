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
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class Ps1RunAheadSettingsTest {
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
    fun ps1RunAheadDefaultsToOff() {
        assertEquals(0, EmulatorSettings().ps1RunAhead)
        withStore { store, _ ->
            assertEquals(0, store.current().ps1RunAhead)
        }
    }

    @Test
    fun ps1RunAheadRoundTripsAcrossRestarts() {
        withStore { store, _ ->
            store.setPs1RunAhead(1)
            assertEquals(1, store.current().ps1RunAhead)
        }
        withStore { store, _ ->
            assertEquals(1, store.current().ps1RunAhead)
            store.setPs1RunAhead(2)
            assertEquals(2, store.current().ps1RunAhead)
        }
        withStore { store, _ ->
            assertEquals(2, store.current().ps1RunAhead)
            store.setPs1RunAhead(0)
            assertEquals(0, store.current().ps1RunAhead)
        }
    }

    @Test
    fun ps1RunAheadSetterClampsToZeroThroughTwo() {
        withStore { store, _ ->
            store.setPs1RunAhead(-1)
            assertEquals(0, store.current().ps1RunAhead)
            store.setPs1RunAhead(3)
            assertEquals(2, store.current().ps1RunAhead)
            store.setPs1RunAhead(99)
            assertEquals(2, store.current().ps1RunAhead)
            store.setPs1RunAhead(1)
            assertEquals(1, store.current().ps1RunAhead)
        }
    }

    @Test
    fun storedOutOfRangeValueIsClampedOnRead() {
        withStore { store, dataStore ->
            dataStore.edit { it[SettingsStore.PS1_RUN_AHEAD] = 7 }
            assertEquals(2, store.current().ps1RunAhead)
            dataStore.edit { it[SettingsStore.PS1_RUN_AHEAD] = -3 }
            assertEquals(0, store.current().ps1RunAhead)
        }
    }

    @Test
    fun ps1RunAheadAndRecompilerAreIndependent() {
        withStore { store, _ ->
            store.setPs1Recompiler(false)
            store.setPs1RunAhead(2)
            assertEquals(false, store.current().ps1Recompiler)
            assertEquals(2, store.current().ps1RunAhead)
            store.setPs1Recompiler(true)
            store.setPs1RunAhead(0)
            assertEquals(true, store.current().ps1Recompiler)
            assertEquals(0, store.current().ps1RunAhead)
        }
    }
}
