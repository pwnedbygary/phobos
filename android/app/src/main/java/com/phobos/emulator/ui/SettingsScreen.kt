package com.phobos.emulator.ui

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.VolumeUp
import androidx.compose.material.icons.rounded.Folder
import androidx.compose.material.icons.rounded.Gamepad
import androidx.compose.material.icons.rounded.Image
import androidx.compose.material.icons.rounded.Info
import androidx.compose.material.icons.rounded.Keyboard
import androidx.compose.material.icons.rounded.Memory
import androidx.compose.material.icons.rounded.Palette
import androidx.compose.material.icons.rounded.Science
import androidx.compose.material.icons.rounded.Speed
import androidx.compose.material.icons.rounded.SportsEsports
import androidx.compose.material.icons.rounded.TouchApp
import androidx.compose.material.icons.rounded.Tv
import androidx.compose.material.icons.rounded.ViewInAr
import androidx.compose.material.icons.rounded.Visibility
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.phobos.emulator.ui.theme.LocalPhobosTheme

/**
 * Top-level Settings page. Each entry is a clickable row that opens its own
 * sub-menu (back-arrow screen), mirroring the Firmware (BIOS) / GPU Driver
 * pop-out pattern — so the main page stays clean instead of one long list.
 */
@Composable
fun SettingsScreen(
    viewModel: MainViewModel,
    onNavigateToAppearance: () -> Unit,
    onNavigateToEmulation: () -> Unit,
    onNavigateToVideo: () -> Unit,
    onNavigateToN64Experimental: () -> Unit,
    onNavigateToAudio: () -> Unit,
    onNavigateToPerformance: () -> Unit,
    onNavigateToTouch: () -> Unit,
    onNavigateToControllerMapping: () -> Unit,
    onNavigateToHotkeys: () -> Unit,
    onNavigateToPaths: () -> Unit,
    onNavigateToVisibility: () -> Unit,
    onNavigateToArtwork: () -> Unit,
    onNavigateToCarts: () -> Unit,
    onNavigateToAbout: () -> Unit
) {
    val themeName = LocalPhobosTheme.current.theme.name
    val appUpdate by viewModel.appUpdate.collectAsState()
    val settings by viewModel.settings.collectAsState()
    LazyColumn(
        modifier = Modifier.fillMaxSize(),
        contentPadding = pageContentPadding(),
        verticalArrangement = Arrangement.spacedBy(16.dp)
    ) {
        item { ScreenHeader("Settings") }
        item {
            SettingsCategory("Personalize") {
                SettingsClickableItem(title = "Appearance", description = "Theme: $themeName · colors, style effects", onClick = onNavigateToAppearance, icon = Icons.Rounded.Palette)
            }
        }
        item {
            SettingsCategory("System") {
                SettingsClickableItem(title = "Emulation", description = "Region, firmware, GPU drivers, auto-save, CPU core", onClick = onNavigateToEmulation, icon = Icons.Rounded.Memory)
                SettingsClickableItem(title = "Video", description = "Color emulation, interframe blending, shaders", onClick = onNavigateToVideo, icon = Icons.Rounded.Tv)
                SettingsClickableItem(title = "N64 Experimental", description = "Rendering, overclocking, debug logging", onClick = onNavigateToN64Experimental, icon = Icons.Rounded.Science)
                SettingsClickableItem(title = "Audio", description = "Mute and audio options", onClick = onNavigateToAudio, icon = Icons.AutoMirrored.Rounded.VolumeUp)
                SettingsClickableItem(title = "Performance Monitor", description = "In-game HUD: FPS, frame times, CPU/GPU, battery", onClick = onNavigateToPerformance, icon = Icons.Rounded.Speed)
                SettingsClickableItem(title = "Paths", description = "Firmware and save directories", onClick = onNavigateToPaths, icon = Icons.Rounded.Folder)
            }
        }
        item {
            SettingsCategory("Controls & Library") {
                SettingsSwitchItem(
                    title = "Show Touch Controls",
                    description = "Display virtual on-screen buttons",
                    checked = settings.showTouchControls,
                    onCheckedChange = { viewModel.setShowTouchControls(it) },
                    icon = Icons.Rounded.TouchApp,
                )
                SettingsClickableItem(title = "Touch Controls", description = "Opacity, size, haptics, D-pad and stick feel, and per-system layouts", onClick = onNavigateToTouch, icon = Icons.Rounded.Gamepad)
                SettingsClickableItem(title = "Controller Mapping", description = "Configure physical or virtual controllers", onClick = onNavigateToControllerMapping, icon = Icons.Rounded.SportsEsports)
                SettingsClickableItem(title = "Hotkeys", description = "Map emulator functions to buttons", onClick = onNavigateToHotkeys, icon = Icons.Rounded.Keyboard)
                SettingsClickableItem(title = "Platform Visibility", description = "Choose which systems to show in your library", onClick = onNavigateToVisibility, icon = Icons.Rounded.Visibility)
                SettingsClickableItem(title = "Artwork", description = "Box art downloads, and what they send", onClick = onNavigateToArtwork, icon = Icons.Rounded.Image)
                SettingsClickableItem(title = "Dioramas & Carts", description = "Console display, game media, presets, cartridges, labels, shells and wear", onClick = onNavigateToCarts, icon = Icons.Rounded.ViewInAr)
            }
        }
        item {
            SettingsCategory("About") {
                val aboutDescription = (appUpdate as? AppUpdateState.Available)
                    ?.let { "Update available: Phobos ${it.update.manifest.versionName}" } ?: "Version, updates, and info"
                SettingsClickableItem(title = "About", description = aboutDescription, onClick = onNavigateToAbout, icon = Icons.Rounded.Info)
            }
        }
    }
}
