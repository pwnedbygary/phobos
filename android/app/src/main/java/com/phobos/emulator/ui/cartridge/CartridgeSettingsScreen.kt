package com.phobos.emulator.ui.cartridge

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.ArrowBack
import androidx.compose.material.icons.automirrored.rounded.VolumeUp
import androidx.compose.material.icons.rounded.BugReport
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
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.phobos.emulator.BuildConfig
import com.phobos.emulator.ui.MainViewModel
import com.phobos.emulator.ui.SettingsCard
import com.phobos.emulator.ui.SettingsClickableItem
import com.phobos.emulator.ui.SettingsSwitchItem
import com.phobos.emulator.ui.theme.LocalPhobosTheme
import com.phobos.emulator.ui.theme.neonBloom
import com.phobos.emulator.ui.theme.neonGlow

/**
 * Settings in Cartridge's language: a narrow sidebar of groups and a pane of the group's rows. The sub-screens are
 * the app's own settings, restyled by the Cartridge effect; this page is only the hub.
 */
@Composable
fun CartridgeSettingsScreen(
    viewModel: MainViewModel,
    onBack: () -> Unit,
    onNavigateToAppearance: () -> Unit,
    onNavigateToEmulation: () -> Unit,
    onNavigateToVideo: () -> Unit,
    onNavigateToN64Experimental: () -> Unit,
    onNavigateToAudio: () -> Unit,
    onNavigateToPerformance: () -> Unit,
    onNavigateToConsole: () -> Unit,
    onNavigateToTouch: () -> Unit,
    onNavigateToControllerMapping: () -> Unit,
    onNavigateToHotkeys: () -> Unit,
    onNavigateToPaths: () -> Unit,
    onNavigateToVisibility: () -> Unit,
    onNavigateToArtwork: () -> Unit,
    onNavigateToCarts: () -> Unit,
    onNavigateToAbout: () -> Unit,
) {
    val theme = LocalPhobosTheme.current
    val scheme = MaterialTheme.colorScheme
    val settings by viewModel.settings.collectAsState()

    val groups = listOf(
        CartridgeSettingGroup(
            "Library",
            listOf(
                CartridgeSettingItem.Entry("Appearance", "Theme: ${theme.theme.name} · colours, style effects", Icons.Rounded.Palette, onNavigateToAppearance),
                CartridgeSettingItem.Entry("Platform Visibility", "Choose which systems appear in the room", Icons.Rounded.Visibility, onNavigateToVisibility),
                CartridgeSettingItem.Entry("Artwork", "Box art downloads, and what they send", Icons.Rounded.Image, onNavigateToArtwork),
                CartridgeSettingItem.Entry("Dioramas & Carts", "Console display, game media, presets, cartridges, labels, shells and wear", Icons.Rounded.ViewInAr, onNavigateToCarts),
            ),
        ),
        CartridgeSettingGroup(
            "System",
            listOf(
                CartridgeSettingItem.Entry("Emulation", "Region, firmware, GPU drivers, auto-save, CPU core", Icons.Rounded.Memory, onNavigateToEmulation),
                CartridgeSettingItem.Entry("Video", "Colour emulation, interframe blending, shaders", Icons.Rounded.Tv, onNavigateToVideo),
                CartridgeSettingItem.Entry("N64 Experimental", "Rendering, overclocking, debug logging", Icons.Rounded.Science, onNavigateToN64Experimental),
                CartridgeSettingItem.Entry("Audio", "Mute and audio options", Icons.AutoMirrored.Rounded.VolumeUp, onNavigateToAudio),
                CartridgeSettingItem.Entry("Performance Monitor", "In-game HUD: FPS, frame times, CPU/GPU, battery", Icons.Rounded.Speed, onNavigateToPerformance),
                CartridgeSettingItem.Entry("Paths", "Firmware and save directories", Icons.Rounded.Folder, onNavigateToPaths),
                CartridgeSettingItem.Entry("Console", "The emulator's log and core messages", Icons.Rounded.BugReport, onNavigateToConsole),
            ),
        ),
        CartridgeSettingGroup(
            "Controls",
            listOf(
                CartridgeSettingItem.Toggle(
                    "Show Touch Controls",
                    "Display virtual on-screen buttons",
                    Icons.Rounded.TouchApp,
                    settings.showTouchControls,
                ) { viewModel.setShowTouchControls(it) },
                CartridgeSettingItem.Entry("Touch Controls", "Opacity, size, haptics, D-pad and stick feel, and per-system layouts", Icons.Rounded.Gamepad, onNavigateToTouch),
                CartridgeSettingItem.Entry("Controller Mapping", "Configure physical or virtual controllers", Icons.Rounded.SportsEsports, onNavigateToControllerMapping),
                CartridgeSettingItem.Entry("Hotkeys", "Map emulator functions to buttons", Icons.Rounded.Keyboard, onNavigateToHotkeys),
            ),
        ),
        CartridgeSettingGroup(
            "About",
            listOf(
                CartridgeSettingItem.Entry("About Phobos", "Version, updates, credits and licences", Icons.Rounded.Info, onNavigateToAbout),
            ),
        ),
    )
    var selected by rememberSaveable { mutableIntStateOf(0) }
    val group = groups[selected.coerceIn(groups.indices)]
    Box(Modifier.fillMaxSize()) {
        Column(Modifier.fillMaxSize()) {
            Row(
                Modifier.fillMaxWidth().padding(horizontal = 20.dp, vertical = 16.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Box(
                    Modifier
                        .size(38.dp)
                        .clip(CircleShape)
                        .background(scheme.onBackground.copy(alpha = 0.07f))
                        .clickable(onClick = onBack),
                    contentAlignment = Alignment.Center,
                ) { Icon(Icons.AutoMirrored.Rounded.ArrowBack, contentDescription = "Back", tint = scheme.onBackground) }
                Spacer(Modifier.width(14.dp))
                Column(Modifier.weight(1f)) {
                    Text(
                        "SETTINGS",
                        style = MaterialTheme.typography.labelSmall.copy(letterSpacing = 2.sp),
                        color = scheme.onBackground.copy(alpha = 0.55f),
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                    val solid = theme.solid
                    val baseSettingsHeadline = MaterialTheme.typography.headlineMedium.copy(fontWeight = FontWeight.Bold)
                    Text(
                        if (solid?.capitalHeaders == true) "PHOBOS" else "Phobos",
                        style = solid?.titleStyle(baseSettingsHeadline) ?: baseSettingsHeadline,
                        color = scheme.onBackground,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = if (theme.retrowave) Modifier.neonBloom(scheme.primary) else Modifier,
                    )
                }
                Spacer(Modifier.width(12.dp))
                Text(
                    "Version ${BuildConfig.VERSION_NAME}",
                    style = MaterialTheme.typography.labelSmall,
                    color = scheme.onBackground.copy(alpha = 0.45f),
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
            BoxWithConstraints(Modifier.weight(1f).fillMaxWidth()) {
                if (!isCompactCartridgeWidth(maxWidth)) {
                    Row(Modifier.fillMaxSize().padding(horizontal = 20.dp)) {
                        Column(
                            Modifier
                                .width(232.dp)
                                .fillMaxHeight()
                                .padding(end = 18.dp),
                            verticalArrangement = Arrangement.spacedBy(4.dp),
                        ) {
                            groups.forEachIndexed { index, item ->
                                val on = index == selected
                                val solid = theme.solid
                                val itemShape = MaterialTheme.shapes.small
                                val tabModifier = when {
                                    on && solid != null -> solid.panel(itemShape, scheme.surfaceContainerHigh)
                                    on && theme.retrowave -> Modifier
                                        .neonGlow(scheme.primary, itemShape, intensity = 0.4f)
                                        .clip(itemShape)
                                        .background(scheme.onBackground.copy(alpha = 0.12f))
                                    on -> Modifier.clip(itemShape).background(scheme.onBackground.copy(alpha = 0.12f))
                                    else -> Modifier.clip(itemShape)
                                }
                                Row(
                                    Modifier
                                        .fillMaxWidth()
                                        .then(tabModifier)
                                        .clickable { selected = index }
                                        .padding(horizontal = 14.dp, vertical = 12.dp),
                                    verticalAlignment = Alignment.CenterVertically,
                                ) {
                                    Text(
                                        item.title,
                                        style = MaterialTheme.typography.titleSmall,
                                        color = scheme.onBackground.copy(alpha = if (on) 0.95f else 0.58f),
                                    )
                                }
                            }
                            Spacer(Modifier.weight(1f))
                            Text(
                                "Phobos · ares cores",
                                style = MaterialTheme.typography.labelSmall,
                                color = scheme.onBackground.copy(alpha = 0.35f),
                                modifier = Modifier.padding(horizontal = 14.dp, vertical = 8.dp),
                            )
                        }
                        Box(
                            Modifier
                                .width(1.dp)
                                .fillMaxHeight()
                                .background(scheme.onBackground.copy(alpha = 0.08f)),
                        )
                        SettingsGroupContent(
                            group = group,
                            modifier = Modifier.weight(1f).fillMaxHeight(),
                            contentPadding = PaddingValues(start = 22.dp, end = 8.dp, bottom = 24.dp),
                        )
                    }
                } else {
                    Column(Modifier.fillMaxSize()) {
                        Row(
                            Modifier
                                .fillMaxWidth()
                                .horizontalScroll(rememberScrollState())
                                .padding(horizontal = 16.dp, vertical = 6.dp),
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            groups.forEachIndexed { index, item ->
                                val on = index == selected
                                val solid = theme.solid
                                val itemShape = MaterialTheme.shapes.small
                                val tabModifier = when {
                                    on && solid != null -> solid.panel(itemShape, scheme.surfaceContainerHigh)
                                    on && theme.retrowave -> Modifier
                                        .neonGlow(scheme.primary, itemShape, intensity = 0.4f)
                                        .clip(itemShape)
                                        .background(scheme.onBackground.copy(alpha = 0.12f))
                                    on -> Modifier.clip(itemShape).background(scheme.onBackground.copy(alpha = 0.12f))
                                    else -> Modifier
                                        .clip(itemShape)
                                        .background(scheme.onBackground.copy(alpha = 0.04f))
                                }
                                Box(
                                    tabModifier
                                        .clickable { selected = index }
                                        .padding(horizontal = 14.dp, vertical = 8.dp),
                                    contentAlignment = Alignment.Center,
                                ) {
                                    Text(
                                        item.title,
                                        style = MaterialTheme.typography.titleSmall,
                                        color = scheme.onBackground.copy(alpha = if (on) 0.95f else 0.58f),
                                        maxLines = 1,
                                    )
                                }
                            }
                        }
                        Box(
                            Modifier
                                .fillMaxWidth()
                                .height(1.dp)
                                .background(scheme.onBackground.copy(alpha = 0.08f)),
                        )
                        SettingsGroupContent(
                            group = group,
                            modifier = Modifier.weight(1f).fillMaxWidth(),
                            contentPadding = PaddingValues(horizontal = 16.dp, vertical = 12.dp),
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun SettingsGroupContent(
    group: CartridgeSettingGroup,
    modifier: Modifier,
    contentPadding: PaddingValues,
) {
    val scheme = MaterialTheme.colorScheme
    LazyColumn(
        modifier = modifier,
        contentPadding = contentPadding,
        verticalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        item {
            Text(
                group.title,
                style = MaterialTheme.typography.headlineSmall.copy(fontWeight = FontWeight.Bold),
                color = scheme.onBackground,
                modifier = Modifier.padding(top = 6.dp, bottom = 6.dp),
            )
        }
        item {
            SettingsCard {
                group.items.forEach { item ->
                    when (item) {
                        is CartridgeSettingItem.Toggle -> SettingsSwitchItem(
                            title = item.title,
                            description = item.description,
                            checked = item.checked,
                            onCheckedChange = item.onCheckedChange,
                            icon = item.icon,
                        )
                        is CartridgeSettingItem.Entry -> SettingsClickableItem(
                            title = item.title,
                            description = item.description,
                            onClick = item.onClick,
                            icon = item.icon,
                        )
                    }
                }
            }
        }
    }
}

private sealed interface CartridgeSettingItem {
    data class Entry(
        val title: String,
        val description: String,
        val icon: ImageVector,
        val onClick: () -> Unit,
    ) : CartridgeSettingItem

    data class Toggle(
        val title: String,
        val description: String,
        val icon: ImageVector,
        val checked: Boolean,
        val onCheckedChange: (Boolean) -> Unit,
    ) : CartridgeSettingItem
}

private data class CartridgeSettingGroup(val title: String, val items: List<CartridgeSettingItem>)
