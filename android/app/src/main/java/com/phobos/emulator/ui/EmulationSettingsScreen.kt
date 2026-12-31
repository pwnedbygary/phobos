package com.phobos.emulator.ui

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material.icons.Icons
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.phobos.emulator.launch.LaunchSystems
import com.phobos.emulator.util.Ps1InternalResolution
import com.phobos.emulator.util.Ps1Renderer
import com.phobos.emulator.util.Ps1TextureFilter

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun EmulationSettingsScreen(
    viewModel: MainViewModel,
    onBack: () -> Unit,
    onNavigateToFirmware: () -> Unit,
    onNavigateToDrivers: () -> Unit
) {
    val settings by viewModel.settings.collectAsState()

    PhobosScaffold(title = "Emulation", onBack = onBack) { innerPadding ->
        LazyColumn(
            modifier = Modifier
                .padding(innerPadding)
                .fillMaxSize(),
            contentPadding = pageContentPadding(),
            verticalArrangement = Arrangement.spacedBy(16.dp)
        ) {
            item {
                SettingsCategory("General") {
                    RegionSelectorItem(settings.regionPreference) { viewModel.setRegionPreference(it) }
                    SettingsClickableItem(
                        title = "Firmware (BIOS)",
                        description = "Manage BIOS and system firmware",
                        onClick = onNavigateToFirmware
                    )
                    SettingsClickableItem(
                        title = "GPU Driver Manager",
                        description = "Install and select custom Adreno drivers",
                        onClick = onNavigateToDrivers
                    )
                    // Fast Boot moved to the pause menu (per-core Boot Options) —
                    // ares only supports it on GB/GBC, NGP/NGPC, PS1, so the
                    // global toggle was a silent no-op on other cores.
                    // Run-Ahead is hidden until the core implements it: the old
                    // switch was never wired to native code.
                    SettingsSwitchItem(
                        title = "Auto-Save State",
                        description = "Save a state snapshot automatically when you quit a game",
                        checked = settings.autoSaveState,
                        onCheckedChange = { viewModel.setAutoSaveState(it) }
                    )
                    SettingsSwitchItem(
                        title = "Auto-Load State",
                        description = "Restore the auto-saved state when a game is loaded",
                        checked = settings.autoLoadState,
                        onCheckedChange = { viewModel.setAutoLoadState(it) }
                    )
                    FastForwardSpeedSelectorItem(settings.fastForwardSpeed) { viewModel.setFastForwardSpeed(it) }
                }
            }
            item {
                SettingsCategory("Performance") {
                    SettingsSwitchItem(
                        title = "Use the fastest CPU core",
                        description = "Keeps emulation on the device's fastest core for steadier frame rates. Turn off to let Android choose.",
                        checked = settings.pinFastestCore,
                        onCheckedChange = { viewModel.setPinFastestCore(it) }
                    )
                    NgcdLoadSpeedItem(settings.ngcdLoadSpeed) { viewModel.setNgcdLoadSpeed(it) }
                    ZxLoadSpeedItem(settings.zxLoadSpeed) { viewModel.setZxLoadSpeed(it) }
                    ZxTapeControlItem(settings.zxTapeAuto) { viewModel.setZxTapeAuto(it) }
                    MsxLoadSpeedItem(settings.msxLoadSpeed) { viewModel.setMsxLoadSpeed(it) }
                }
            }
            item {
                SettingsCategory("PlayStation") {
                    val ps1Renderer = Ps1Renderer.normalize(settings.ps1Renderer)
                    val ps1Filter = Ps1TextureFilter.normalize(settings.ps1TextureFilter)
                    Ps1RendererItem(ps1Renderer) { viewModel.setPs1Renderer(it) }
                    Ps1InternalResolutionItem(
                        current = settings.ps1InternalResolution,
                        enabled = ps1PreLaunchResolutionEnabled(ps1Renderer),
                    ) { viewModel.setPs1InternalResolution(it) }
                    Ps1TextureFilterItem(
                        current = ps1Filter,
                        renderer = ps1Renderer,
                        enabled = ps1PreLaunchFilteringEnabled(ps1Renderer),
                    ) { viewModel.setPs1TextureFilter(it) }
                    Ps1AnisotropyItem(
                        current = settings.ps1Anisotropy,
                        renderer = ps1Renderer,
                        filter = ps1Filter,
                    ) { viewModel.setPs1Anisotropy(it) }
                }
            }
            item {
                SettingsCategory("PlayStation Portable", badge = { ExperimentalBadge(LaunchSystems.PSP, Modifier.padding(start = 8.dp)) }) {
                    PspRendererItem(settings.pspRenderer) { viewModel.setPspRenderer(it) }
                    PspResolutionItem(settings.pspResolution) { viewModel.setPspResolution(it) }
                    PspDrawingThreadsItem(settings.pspDrawingThreads) { viewModel.setPspDrawingThreads(it) }
                    PspGeTimingItem(settings.pspGeTiming) { viewModel.setPspGeTiming(it) }
                    PspFastFileIoItem(settings.pspFastFileIo) { viewModel.setPspFastFileIo(it) }
                    // (PspGraphicsOverlapItem not offered till On is faster than Off on the RP6)
                    PspRightStickItem(settings.pspRightStick) { viewModel.setPspRightStick(it) }
                }
            }
        }
    }
}
