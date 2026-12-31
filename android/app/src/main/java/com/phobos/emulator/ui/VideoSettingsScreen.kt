package com.phobos.emulator.ui

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material.icons.Icons
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun VideoSettingsScreen(
    viewModel: MainViewModel,
    onBack: () -> Unit,
    onNavigateToShaders: () -> Unit
) {
    val settings by viewModel.settings.collectAsState()

    PhobosScaffold(title = "Video", onBack = onBack) { innerPadding ->
        LazyColumn(
            modifier = Modifier
                .padding(innerPadding)
                .fillMaxSize(),
            contentPadding = pageContentPadding(),
            verticalArrangement = Arrangement.spacedBy(16.dp)
        ) {
            item {
                SettingsCategory("Video") {
                    SettingsSwitchItem(
                        title = "Color Emulation",
                        description = "Matches colors to how they look on real hardware. Applies immediately.",
                        checked = settings.colorEmulation,
                        onCheckedChange = { viewModel.setColorEmulation(it) }
                    )
                    SettingsSwitchItem(
                        title = "Interframe Blending",
                        description = "Emulates LCD translucency effects. Applies immediately.",
                        checked = settings.interframeBlending,
                        onCheckedChange = { viewModel.setInterframeBlending(it) }
                    )
                    SettingsSwitchItem(
                        title = "Overscan",
                        description = "Shows the border around the picture, which TVs hid. Applies immediately.",
                        checked = settings.overscan,
                        onCheckedChange = { viewModel.setOverscan(it) }
                    )
                    SettingsSwitchItem(
                        title = "Pixel Accuracy",
                        description = "Uses dot-accurate rendering on SNES, GBA, and WonderSwan instead of faster scanline mode. Applies on next game load.",
                        checked = settings.pixelAccuracy,
                        onCheckedChange = { viewModel.setPixelAccuracy(it) }
                    )
                    SettingsSwitchItem(
                        title = "Low-Latency High Refresh",
                        description = "Keeps high-refresh display modes (such as 120 Hz for clean-multiple 60 Hz games) " +
                            "to cut Android compositor latency; off downshifts to 60 Hz for battery savings. " +
                            "PAL 50 Hz and other non-multiple systems use their closest rate automatically.",
                        checked = settings.lowLatencyHighRefresh,
                        onCheckedChange = { viewModel.setLowLatencyHighRefresh(it) }
                    )
                    SettingsSwitchItem(
                        title = "Full Screen Mode",
                        description = "Hides the status bar in the menus, and all system bars in games",
                        checked = settings.fullScreenMode,
                        onCheckedChange = { viewModel.setFullScreenMode(it) }
                    )
                    SettingsClickableItem(
                        title = "Shaders",
                        description = "Apply Slang shader presets (CRT, LCD, etc)",
                        onClick = onNavigateToShaders
                    )
                }
            }
        }
    }
}
