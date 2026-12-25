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
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class Ps1RecompilerSettingsTest {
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
    fun ps1RecompilerDefaultsToTrue() {
        assertTrue(EmulatorSettings().ps1Recompiler)
        withStore { store, _ ->
            assertTrue(store.current().ps1Recompiler)
        }
    }

    @Test
    fun ps1RecompilerRoundTripsAcrossRestarts() {
        withStore { store, _ ->
            store.setPs1Recompiler(false)
            assertFalse(store.current().ps1Recompiler)
        }
        withStore { store, _ ->
            assertFalse(store.current().ps1Recompiler)
            store.setPs1Recompiler(true)
            assertTrue(store.current().ps1Recompiler)
        }
        withStore { store, _ ->
            assertTrue(store.current().ps1Recompiler)
        }
    }

    @Test
    fun preStoredFalseReadsBackCleanly() {
        withStore { store, dataStore ->
            dataStore.edit { it[SettingsStore.PS1_RECOMPILER] = false }
            assertFalse(store.current().ps1Recompiler)
        }
    }

    @Test
    fun ps1AndN64RecompilerSettingsAreIndependent() {
        withStore { store, _ ->
            assertTrue(store.current().ps1Recompiler)
            assertTrue(store.current().n64Recompiler)

            store.setPs1Recompiler(false)
            assertFalse(store.current().ps1Recompiler)
            assertTrue(store.current().n64Recompiler)

            store.setN64Recompiler(false)
            assertFalse(store.current().ps1Recompiler)
            assertFalse(store.current().n64Recompiler)

            store.setPs1Recompiler(true)
            assertEquals(true, store.current().ps1Recompiler)
            assertEquals(false, store.current().n64Recompiler)
        }
    }
}
