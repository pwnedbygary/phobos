package com.phobos.emulator.ui

import androidx.compose.runtime.Composable
import com.phobos.emulator.ui.cartridge.CartridgeSystemScreen

@Composable
fun SystemDetailScreen(
    encodedSystemName: String,
    viewModel: MainViewModel,
    onBack: () -> Unit,
    onRomClick: (String, String) -> Unit,
) {
    CartridgeSystemScreen(encodedSystemName, viewModel, onBack, onRomClick)
}
