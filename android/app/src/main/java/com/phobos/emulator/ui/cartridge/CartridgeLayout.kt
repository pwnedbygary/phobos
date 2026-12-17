package com.phobos.emulator.ui.cartridge

import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp

/** Width below which Cartridge screens switch from landscape two-pane/single-row layouts to compact portrait layouts. */
internal val CARTRIDGE_COMPACT_WIDTH: Dp = 600.dp

internal fun isCompactCartridgeWidth(maxWidth: Dp): Boolean = maxWidth < CARTRIDGE_COMPACT_WIDTH
