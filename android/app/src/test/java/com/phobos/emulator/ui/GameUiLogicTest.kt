package com.phobos.emulator.ui

import com.phobos.emulator.data.EmulatorSettings
import com.phobos.emulator.input.HotkeyAction
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Pure decision logic of the game screen, pause menu and MainViewModel: save-state slot names,
 * labels and ordering, saved-state disc notes, ZX per-game scheme precedence, direct-slot hotkey
 * parsing, N64 pak cycling, slow-motion speed and menu item gating.
 */
class GameUiLogicTest {

    @Test
    fun saveStateSlotNamesLabelsAndSidecars() {
        assertEquals("Game.state0", stateSlotFileName("Game", 0))
        assertEquals("Game.state9", stateSlotFileName("Game", 9))
        assertEquals("Game.state.auto", stateSlotFileName("Game", -1))
        assertEquals("any negative slot is Auto", "Game.state.auto", stateSlotFileName("Game", -7))
        assertEquals("Game.state3.thumb", stateThumbnailFileName("Game.state3"))
        assertEquals("Game.state.auto.disc", stateDiscFileName("Game.state.auto"))

        assertEquals("Auto", stateSlotLabel(-1))
        assertEquals("Slot 0", stateSlotLabel(0))
        assertEquals("Slot 9", stateSlotLabel(9))
        assertEquals("Slot Auto", stateSlotDisplayLabel(-1))
        assertEquals("Slot 0", stateSlotDisplayLabel(0))
        assertEquals("Slot 9", stateSlotDisplayLabel(9))
    }

    @Test
    fun savedStateDiscNotesParseOneBasedAndRejectMalformed() {
        assertEquals(0, parseStateDiscNote("1"))
        assertEquals(1, parseStateDiscNote("2"))
        assertEquals("whitespace trimmed", 2, parseStateDiscNote("  3 \n"))
        assertNull("disc numbers are 1-based", parseStateDiscNote("0"))
        assertNull("negative note is malformed", parseStateDiscNote("-1"))
        assertNull(parseStateDiscNote(""))
        assertNull(parseStateDiscNote("disc 2"))
        assertNull("overflow doesn't wrap", parseStateDiscNote("999999999999"))
        assertNull(parseStateDiscNote(null))
    }

    @Test
    fun slotsCycleThroughZeroToNineThenAutoInBothDirections() {
        val forward = (0 until 11).runningFold(0) { slot, _ -> nextStateSlot(slot) }
        assertEquals((0..9).toList() + listOf(-1, 0), forward)
        val backward = (0 until 11).runningFold(0) { slot, _ -> previousStateSlot(slot) }
        assertEquals(listOf(0, -1) + (9 downTo 1).toList() + listOf(0), backward)
        assertEquals(MainViewModel.AUTO_STATE_SLOT, nextStateSlot(9))
        assertEquals(0, nextStateSlot(MainViewModel.AUTO_STATE_SLOT))
        assertEquals(9, previousStateSlot(MainViewModel.AUTO_STATE_SLOT))
        assertEquals(MainViewModel.AUTO_STATE_SLOT, previousStateSlot(0))
    }

    @Test
    fun zxControlSchemeTakesGameThenSystemThenKempston() {
        val empty = EmulatorSettings()
        assertEquals(0, resolveZxControlScheme(empty, "ZX Spectrum", "Manic Miner.z80"))

        val system = EmulatorSettings(zxControlScheme = mapOf("ZX Spectrum" to 1))
        assertEquals(1, resolveZxControlScheme(system, "ZX Spectrum", "Manic Miner.z80"))
        assertEquals("a different system isn't matched by prefix", 0, resolveZxControlScheme(system, "ZX Spectrum 128", "Manic Miner.z80"))

        val game = EmulatorSettings(
            zxControlScheme = mapOf(
                "ZX Spectrum" to 1,
                "ZX Spectrum/Manic Miner.z80" to 2,
                "ZX Spectrum/Jet Set Willy.z80" to 3,
            ),
        )
        assertEquals("a game's scheme overrides its system's", 2, resolveZxControlScheme(game, "ZX Spectrum", "Manic Miner.z80"))
        assertEquals("another game still gets the system's", 1, resolveZxControlScheme(game, "ZX Spectrum", "Skool Daze.z80"))
        assertEquals(3, resolveZxControlScheme(game, "ZX Spectrum", "Jet Set Willy.z80"))
    }

    @Test
    fun directSlotHotkeysAcceptOnlySlotsOneThroughNine() {
        for (slot in 1..9) {
            assertEquals(SlotHotkey(save = true, slot = slot), directSlotHotkey("${HotkeyAction.SAVE_SLOT_PREFIX}$slot"))
            assertEquals(SlotHotkey(save = false, slot = slot), directSlotHotkey("${HotkeyAction.LOAD_SLOT_PREFIX}$slot"))
        }
        for (action in listOf(
            "${HotkeyAction.SAVE_SLOT_PREFIX}0",
            "${HotkeyAction.SAVE_SLOT_PREFIX}10",
            "${HotkeyAction.SAVE_SLOT_PREFIX}-1",
            "${HotkeyAction.SAVE_SLOT_PREFIX}",
            "${HotkeyAction.SAVE_SLOT_PREFIX} 1",
            "${HotkeyAction.SAVE_SLOT_PREFIX}1x",
            "${HotkeyAction.LOAD_SLOT_PREFIX}0",
            "${HotkeyAction.LOAD_SLOT_PREFIX}10",
            "${HotkeyAction.LOAD_SLOT_PREFIX}abc",
            HotkeyAction.SAVE_STATE,
            HotkeyAction.LOAD_STATE,
            HotkeyAction.PAUSE,
            "",
        )) {
            assertNull(action, directSlotHotkey(action))
        }
        assertEquals(
            "every direct slot action the hotkey page binds parses to its action",
            HotkeyAction.DIRECT_SLOTS.size,
            HotkeyAction.DIRECT_SLOTS.count { directSlotHotkey(it) != null },
        )
    }

    @Test
    fun n64PakHotkeyCyclesAutoNoneRumbleControllerAndFallsBackFromUnknown() {
        assertEquals("None", nextN64Pak("Auto"))
        assertEquals("Rumble Pak", nextN64Pak("None"))
        assertEquals("Controller Pak", nextN64Pak("Rumble Pak"))
        assertEquals("Auto", nextN64Pak("Controller Pak"))
        assertEquals("an unknown stored pak moves to the first pak", "Auto", nextN64Pak("A_FUTURE_PAK"))
    }

    @Test
    fun slowMotionRunsHalfSpeedOnlyWhileHeld() {
        assertEquals(0.5f, SLOW_MOTION_SPEED, 0f)
        assertEquals(0.5f, slowMotionSpeed(held = true), 0f)
        assertEquals(1.0f, slowMotionSpeed(held = false), 0f)
    }

    @Test
    fun fastBootMenuItemShowsOnlyForSystemsTheCoreSupports() {
        for (system in listOf("Game Boy", "Game Boy Color", "Neo Geo Pocket", "Neo Geo Pocket Color", "PlayStation")) {
            assertTrue(system, supportsFastBoot(system))
        }
        for (system in listOf("Game Boy Advance", "Nintendo 64", "PlayStation Portable", "SNES", "Mega Drive", "")) {
            assertFalse(system, supportsFastBoot(system))
        }
    }

    @Test
    fun discQuickActionDependsOnTheSystem() {
        assertEquals("Disk", discButtonLabel("Nintendo 64"))
        assertEquals("Disk", discButtonLabel("Nintendo 64DD"))
        assertEquals("Disc", discButtonLabel("PlayStation"))
        assertEquals("Side", discButtonLabel("Mega LD"))
        assertEquals("Side", discButtonLabel("PC Engine LD"))
        assertNull(discButtonLabel("Mega Drive"))
        assertNull(discButtonLabel("PC Engine CD"))
        assertNull(discButtonLabel("PlayStation Portable"))
        assertNull(discButtonLabel("SNES"))

        assertTrue(isLaserActive("Mega LD"))
        assertTrue(isLaserActive("PC Engine LD"))
        assertFalse(isLaserActive("Mega Drive"))
        assertFalse(isLaserActive("PlayStation"))
        assertFalse(isLaserActive("Nintendo 64"))
    }
}
