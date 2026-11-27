package com.phobos.emulator.ui

import androidx.compose.runtime.Composable
import com.phobos.emulator.ui.cartridge.CartridgeLibraryScreen
import com.phobos.emulator.ui.theme.ConsoleArtPalette
import com.phobos.emulator.ui.theme.ConsoleColors
import com.phobos.emulator.ui.theme.ConsoleTreatment

/** Shared console-art rendering bundle used by Cartouche tiles and fallback hardware plates. */
class LibraryArt(val treatment: ConsoleTreatment, val palette: ConsoleArtPalette, val colors: ConsoleColors)

@Composable
fun LibraryScreen(viewModel: MainViewModel, onSystemClick: (String) -> Unit) {
    CartridgeLibraryScreen(viewModel, onSystemClick)
}
