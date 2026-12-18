package com.phobos.emulator.ui

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material3.FilterChip
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.phobos.emulator.art.BundledLabelIndex
import com.phobos.emulator.art.LabelMatch
import com.phobos.emulator.data.DioramasPreset
import com.phobos.emulator.data.GameMediaDisplay
import com.phobos.emulator.data.GameTitleDisplay
import com.phobos.emulator.data.PlatformIconPack

/**
 * Settings → Dioramas & Carts: presets, whether Home shows 3D console dioramas or 2D platform icons, how game media
 * is shown (2D box art, 3D boxes or 3D carts/discs), cart shells and label scans, and what the label server receives.
 * Every label the painter draws with is a bundled font; a missing bundle is a build error, not a silent system font.
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun CartsSettingsScreen(viewModel: MainViewModel, onBack: () -> Unit) {
    val settings by viewModel.settings.collectAsState()
    val labelState by BundledLabelIndex.state.collectAsState()
    val context = androidx.compose.ui.platform.LocalContext.current
    androidx.compose.runtime.LaunchedEffect(Unit) {
        kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) { BundledLabelIndex.load(context) }
    }
    val activePreset = DioramasPreset.match(settings.consoleDioramas, settings.gameMediaDisplay)
    val consoleChoices = listOf("2D Console Icons", "3D Console Diorama")
    val consoleCurrent = if (settings.consoleDioramas) "3D Console Diorama" else "2D Console Icons"

    PhobosScaffold(title = "Dioramas & Carts", onBack = onBack) { innerPadding ->
        LazyColumn(
            modifier = Modifier
                .padding(innerPadding)
                .fillMaxSize(),
            contentPadding = pageContentPadding(),
            verticalArrangement = Arrangement.spacedBy(16.dp)
        ) {
            item {
                SettingsCategory("Presets") {
                    FlowRow(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(horizontal = 16.dp, vertical = 12.dp),
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        DioramasPreset.entries.forEach { preset ->
                            FilterChip(
                                selected = activePreset == preset,
                                onClick = { viewModel.applyDioramasPreset(preset) },
                                label = { Text(preset.label) },
                            )
                        }
                    }
                }
            }
            item {
                SettingsCategory("Console Display") {
                    SettingsDropdownItem(
                        title = "Console display",
                        description = if (settings.consoleDioramas) {
                            "Show interactive 3D consoles on the Home screen."
                        } else {
                            "Show 2D platform icons on the Home screen."
                        },
                        current = consoleCurrent,
                        options = consoleChoices,
                        label = { it },
                        onSelect = { viewModel.setConsoleDioramas(it == "3D Console Diorama") },
                    )
                    if (!settings.consoleDioramas) {
                        SettingsDropdownItem(
                            title = "Platform icon pack",
                            description = settings.platformIconPack.description,
                            current = settings.platformIconPack,
                            options = PlatformIconPack.entries,
                            label = { it.label },
                            onSelect = { viewModel.setPlatformIconPack(it) },
                        )
                    } else {
                        Text(
                            "2D platform icons are used as the fallback while a game is suspended.",
                            style = MaterialTheme.typography.bodyMedium,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            modifier = Modifier.padding(horizontal = 16.dp, vertical = 10.dp),
                        )
                    }
                }
            }
            item {
                SettingsCategory("Game Media") {
                    SettingsDropdownItem(
                        title = "Game media",
                        description = settings.gameMediaDisplay.description,
                        current = settings.gameMediaDisplay,
                        options = GameMediaDisplay.entries,
                        label = { it.label },
                        onSelect = { viewModel.setGameMediaDisplay(it) },
                    )
                    SettingsDropdownItem(
                        title = "Game titles",
                        description = settings.gameTitleDisplay.description,
                        current = settings.gameTitleDisplay,
                        options = GameTitleDisplay.entries,
                        label = { it.label },
                        onSelect = { viewModel.setGameTitleDisplay(it) },
                    )
                    Text(
                        "Box-art downloads are managed in Settings → Artwork.",
                        style = MaterialTheme.typography.bodyMedium,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.padding(horizontal = 16.dp, vertical = 10.dp),
                    )
                }
            }
            item {
                SettingsCategory("Cart Shells & Labels") {
                    if (settings.gameMediaDisplay == GameMediaDisplay.CARTS_3D) {
                        SettingsSwitchItem(
                            title = "Real Label Scans",
                            description = "Each cart's printed label from the LaunchBox Games Database, cropped to the " +
                                "shell; box art and a generated label cover the rest. Downloads follow the artwork " +
                                "queue and never start while a game is loading or running.",
                            checked = settings.realLabels,
                            onCheckedChange = { viewModel.setRealLabels(it) }
                        )
                        SettingsSwitchItem(
                            title = "Special Editions",
                            description = "Cartridge's special shells for known games (gold Zelda, the Pokemon colours) " +
                                "unless switched off.",
                            checked = settings.cartsSpecialEditions,
                            onCheckedChange = { viewModel.setCartsSpecialEditions(it) }
                        )
                        SettingsSwitchItem(
                            title = "Wear",
                            description = "Scuffs, yellowing and worn labels that build with the game's play time; off " +
                                "shows every shell new.",
                            checked = settings.cartsWear,
                            onCheckedChange = { viewModel.setCartsWear(it) }
                        )
                        SettingsSwitchItem(
                            title = "GBA Engraving",
                            description = "Cycles None, Badge, Lines on Game Boy Advance carts: currently " +
                                "${settings.cartsEngraving.replaceFirstChar { it.uppercase() }}. The Cartridge wordmark is never drawn.",
                            checked = settings.cartsEngraving != "none",
                            onCheckedChange = {
                                viewModel.setCartsEngraving(
                                    when (settings.cartsEngraving) {
                                        "none" -> "badge"
                                        "badge" -> "lines"
                                        else -> "none"
                                    }
                                )
                            }
                        )
                    } else {
                        Text(
                            "Cart shell and label options apply to 3D Carts & Discs.",
                            style = MaterialTheme.typography.bodyMedium,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            modifier = Modifier.padding(16.dp),
                        )
                    }
                }
            }
            item {
                SettingsCategory("Labels") {
                    val state = labelState
                    val text = when (state) {
                        is BundledLabelIndex.State.Ready ->
                            "The bundled label index is ready: ${state.entries} games across the systems it covers."
                        is BundledLabelIndex.State.Unavailable ->
                            "Labels are on, but the bundled index could not be read: ${state.reason}. Carts fall back " +
                                "to box art and generated labels."
                        else -> "The bundled label index loads when it is first needed."
                    }
                    Text(
                        text,
                        style = MaterialTheme.typography.bodyMedium,
                        modifier = Modifier.padding(16.dp),
                    )
                }
            }
            item {
                SettingsCategory("What's Sent") {
                    Text(
                        "When real labels are on, Phobos downloads a game's label scans from " +
                            "${LabelMatch.LABEL_BASE.removePrefix("https://")}. Matching happens on the device: the " +
                            "request carries only the scan's file name from the bundled index (a UUID), not the game's " +
                            "name, plus your device's IP address and \"Phobos\" with its version. Box art is the " +
                            "path that puts names in a URL, as the Artwork page describes. The label index ships " +
                            "with Phobos; it is the LaunchBox Games Database's data, whose right to redistribute is " +
                            "not established - an accepted risk of shipping it, not a licence. Neither the LaunchBox " +
                            "Games Database nor libretro-thumbnails publishes terms for its pictures; the pictures are " +
                            "each game's developers' and publishers' work.",
                        style = MaterialTheme.typography.bodyMedium,
                        modifier = Modifier.padding(16.dp),
                    )
                }
            }
        }
    }
}
