package com.phobos.emulator.ui.cartridge

import org.junit.Assert.assertEquals
import org.junit.Test

class CartridgeGridNavigationTest {
    @Test
    fun gridColumnCountMatchesAdaptiveFormulaWithMinimumTwo() {
        assertEquals(2, gridColumnCount(0f))
        assertEquals(2, gridColumnCount(320f))
        assertEquals(2, gridColumnCount(412f))
        assertEquals(3, gridColumnCount(460f))
        assertEquals(5, gridColumnCount(800f))
    }

    @Test
    fun gridRowStepMovesDownAndUpByColumns() {
        // 10 items in 4 columns:
        // row 0: 0 1 2 3
        // row 1: 4 5 6 7
        // row 2: 8 9
        assertEquals(5, gridRowStep(focused = 1, deltaRows = 1, columns = 4, count = 10))
        assertEquals(1, gridRowStep(focused = 5, deltaRows = -1, columns = 4, count = 10))
    }

    @Test
    fun gridRowStepTopRowUpIsNoOp() {
        assertEquals(0, gridRowStep(focused = 0, deltaRows = -1, columns = 4, count = 10))
        assertEquals(2, gridRowStep(focused = 2, deltaRows = -1, columns = 4, count = 10))
        assertEquals(3, gridRowStep(focused = 3, deltaRows = -1, columns = 4, count = 10))
    }

    @Test
    fun gridRowStepBottomRowDownIsNoOp() {
        assertEquals(8, gridRowStep(focused = 8, deltaRows = 1, columns = 4, count = 10))
        assertEquals(9, gridRowStep(focused = 9, deltaRows = 1, columns = 4, count = 10))
    }

    @Test
    fun gridRowStepDownOntoPartialLastRowClampsToLastItem() {
        // Item 6 is on row 1 col 2; row 2 only has items 8 and 9, so 6 + 4 = 10 clamps to 9.
        assertEquals(9, gridRowStep(focused = 6, deltaRows = 1, columns = 4, count = 10))
        assertEquals(9, gridRowStep(focused = 7, deltaRows = 1, columns = 4, count = 10))
    }

    @Test
    fun gridRowStepEmptyListReturnsZero() {
        assertEquals(0, gridRowStep(focused = 0, deltaRows = 1, columns = 4, count = 0))
        assertEquals(0, gridRowStep(focused = 3, deltaRows = -1, columns = 4, count = 0))
    }
}
