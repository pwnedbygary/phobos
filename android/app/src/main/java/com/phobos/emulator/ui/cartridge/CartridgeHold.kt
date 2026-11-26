package com.phobos.emulator.ui.cartridge

import com.phobos.emulator.ui.KeyHold

/**
 * The Cartridge pages' A key: a short press accepts what is focused, a held press opens its game menu. The pages
 * own the timer; this only says whether a press started, ran out or ended in a click, so the rule can be tested
 * without a device.
 */
internal class CartridgeHold {
    private val key = KeyHold()

    /** The key went down: true when a hold timer should start. */
    fun down(repeatCount: Int): Boolean = key.press(repeatCount)

    /** The timer ran out while the key was still down: true when the menu should open. */
    fun timeout(): Boolean = key.timeout()

    /** The key came up: true when it was a short press and the focused item should be accepted. */
    fun up(canceled: Boolean): Boolean {
        if (canceled) {
            key.cancel()
            return false
        }
        return key.release()
    }

    /** Forget a press whose window or page went away. */
    fun cancel() = key.cancel()
}
