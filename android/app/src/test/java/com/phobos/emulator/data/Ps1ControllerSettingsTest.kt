package com.phobos.emulator.data

import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.PreferenceDataStoreFactory
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.edit
import com.phobos.emulator.util.Ps1ControllerFeel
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
 * PS1 DualShock controller feel settings: defaults matching DuckStation (133% sensitivity,
 * 0% deadzone, analog-in-digital on), persistence across restarts, setter/read clamping and
 * independence from every other system's settings.
 */
class Ps1ControllerSettingsTest {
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
    fun controllerFeelDefaultsMatchDuckStation() {
        val defaults = EmulatorSettings()
        assertEquals(133, defaults.ps1AnalogSensitivity)
        assertEquals(0, defaults.ps1AnalogDeadzone)
        assertTrue(defaults.ps1AnalogInDigitalMode)
        assertEquals(listOf(100, 110, 120, 125, 133, 140, 150), Ps1ControllerFeel.sensitivityOptions)
        assertEquals(listOf(0, 5, 10, 15, 20, 25, 30), Ps1ControllerFeel.deadzoneOptions)
        assertEquals("133%", Ps1ControllerFeel.sensitivityLabel(133))
        assertEquals("0%", Ps1ControllerFeel.deadzoneLabel(0))
        withStore { store, _ ->
            val s = store.current()
            assertEquals(133, s.ps1AnalogSensitivity)
            assertEquals(0, s.ps1AnalogDeadzone)
            assertTrue(s.ps1AnalogInDigitalMode)
        }
    }

    @Test
    fun controllerFeelRoundTripsAcrossRestarts() {
        withStore { store, _ ->
            store.setPs1AnalogSensitivity(125)
            store.setPs1AnalogDeadzone(15)
            store.setPs1AnalogInDigitalMode(false)
            assertEquals(125, store.current().ps1AnalogSensitivity)
            assertEquals(15, store.current().ps1AnalogDeadzone)
            assertFalse(store.current().ps1AnalogInDigitalMode)
        }
        withStore { store, _ ->
            assertEquals(125, store.current().ps1AnalogSensitivity)
            assertEquals(15, store.current().ps1AnalogDeadzone)
            assertFalse(store.current().ps1AnalogInDigitalMode)
            store.setPs1AnalogSensitivity(150)
            store.setPs1AnalogDeadzone(30)
            store.setPs1AnalogInDigitalMode(true)
            assertEquals(150, store.current().ps1AnalogSensitivity)
            assertEquals(30, store.current().ps1AnalogDeadzone)
            assertTrue(store.current().ps1AnalogInDigitalMode)
        }
    }

    @Test
    fun settersClampToValidRanges() {
        withStore { store, _ ->
            store.setPs1AnalogSensitivity(50)
            assertEquals(100, store.current().ps1AnalogSensitivity)
            store.setPs1AnalogSensitivity(999)
            assertEquals(150, store.current().ps1AnalogSensitivity)
            store.setPs1AnalogDeadzone(-7)
            assertEquals(0, store.current().ps1AnalogDeadzone)
            store.setPs1AnalogDeadzone(99)
            assertEquals(30, store.current().ps1AnalogDeadzone)
        }
    }

    @Test
    fun storedOutOfRangeValuesClampOnRead() {
        withStore { store, dataStore ->
            dataStore.edit { it[SettingsStore.PS1_ANALOG_SENSITIVITY] = 1 }
            dataStore.edit { it[SettingsStore.PS1_ANALOG_DEADZONE] = 200 }
            assertEquals(100, store.current().ps1AnalogSensitivity)
            assertEquals(30, store.current().ps1AnalogDeadzone)
            dataStore.edit { it[SettingsStore.PS1_ANALOG_SENSITIVITY] = 400 }
            assertEquals(150, store.current().ps1AnalogSensitivity)
        }
    }

    @Test
    fun controllerFeelIsIndependentFromOtherSystemSettings() {
        withStore { store, _ ->
            store.setPs1AnalogMode(false)
            store.setPs1Recompiler(false)
            store.setPs1RunAhead(2)
            store.setN64Recompiler(false)
            store.setN64Upscale(4)
            store.setPspRenderer(1)
            store.setPspResolution(3)
            store.setPs1AnalogSensitivity(120)
            store.setPs1AnalogDeadzone(10)
            store.setPs1AnalogInDigitalMode(false)
            val s = store.current()
            assertEquals(120, s.ps1AnalogSensitivity)
            assertEquals(10, s.ps1AnalogDeadzone)
            assertFalse(s.ps1AnalogInDigitalMode)
            assertEquals(false, s.ps1AnalogMode)
            assertEquals(false, s.ps1Recompiler)
            assertEquals(2, s.ps1RunAhead)
            assertEquals(false, s.n64Recompiler)
            assertEquals(4, s.n64Upscale)
            assertEquals(1, s.pspRenderer)
            assertEquals(3, s.pspResolution)
            assertEquals(100, Ps1ControllerFeel.clampSensitivity(1))
            assertEquals(150, Ps1ControllerFeel.clampSensitivity(151))
            assertEquals(0, Ps1ControllerFeel.clampDeadzone(-1))
            assertEquals(30, Ps1ControllerFeel.clampDeadzone(31))
        }
    }
}
