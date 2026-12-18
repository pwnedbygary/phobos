package com.phobos.emulator.ui

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.AutoAwesome
import androidx.compose.material.icons.rounded.PlayArrow
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.phobos.emulator.data.CatalogBackdrop
import com.phobos.emulator.data.EmulatorSettings
import com.phobos.emulator.data.GlassBackdropScene
import com.phobos.emulator.data.GlassEffects
import com.phobos.emulator.data.PixelBackdropScene
import com.phobos.emulator.data.RetrowaveBackdropScene
import com.phobos.emulator.data.ScreensaverDelay
import com.phobos.emulator.data.UiEffects
import com.phobos.emulator.data.XmbBackdropScene
import com.phobos.emulator.data.XmbToneMotion
import com.phobos.emulator.ui.theme.LocalPhobosTheme
import com.phobos.emulator.ui.theme.ThemeRegistry
import com.phobos.emulator.ui.theme.SolidUi
import com.phobos.emulator.ui.theme.pillShape
import com.phobos.emulator.ui.theme.style

private val XMB_SCREENSAVER_BACKDROPS = setOf(
    CatalogBackdrop.XMB_WAVES,
    CatalogBackdrop.XMB_CALM,
    CatalogBackdrop.XMB_DEEP,
)

@Composable
fun AppearanceSettingsScreen(viewModel: MainViewModel, onBack: () -> Unit) {
    val settings by viewModel.settings.collectAsState()
    val shown = LocalPhobosTheme.current
    var showPicker by remember { mutableStateOf(false) }

    PhobosScaffold(title = "Appearance", onBack = onBack) { innerPadding ->
        LazyColumn(
            modifier = Modifier.padding(innerPadding).fillMaxSize(),
            contentPadding = pageContentPadding(),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            item {
                CurrentThemeCard(onBrowse = { showPicker = true })
            }
            item {
                SettingsCategory("Effects") {
                    SettingsDropdownItem(
                        title = "Style effects",
                        description = settings.uiEffects.description,
                        current = settings.uiEffects,
                        options = UiEffects.entries,
                        label = { it.label },
                        onSelect = { viewModel.setUiEffects(it) },
                    )
                    BackdropDropdown(settings, viewModel)
                    if (settings.uiEffects == UiEffects.XMB || settings.screensaverBackdrop in XMB_SCREENSAVER_BACKDROPS) {
                        SettingsDropdownItem(
                            title = "XMB colors",
                            description = settings.xmbToneMotion.description,
                            current = settings.xmbToneMotion,
                            options = XmbToneMotion.entries,
                            label = { it.label },
                            onSelect = { viewModel.setXmbToneMotion(it) },
                        )
                    }
                    SettingsSwitchItem(
                        title = "Intro",
                        description = "Mars and its moon as Phobos opens. Any button or a tap skips it.",
                        checked = settings.introAnimation,
                        onCheckedChange = { viewModel.setIntroAnimation(it) },
                    )
                    SettingsDropdownItem(
                        title = "Screensaver",
                        description = settings.screensaverDelay.description,
                        current = settings.screensaverDelay,
                        options = ScreensaverDelay.entries,
                        label = { it.label },
                        onSelect = { viewModel.setScreensaverDelay(it) },
                    )
                    SettingsDropdownItem(
                        title = "Screensaver backdrop",
                        description = settings.screensaverBackdrop.description,
                        current = settings.screensaverBackdrop,
                        options = CatalogBackdrop.screensaverChoices,
                        label = { it.menuLabel },
                        onSelect = { viewModel.setScreensaverBackdrop(it) },
                    )
                    SettingsClickableItem(
                        title = "Preview screensaver",
                        description = "Shows it now. Any button or a tap ends it.",
                        onClick = { viewModel.showScreensaver() },
                        trailingIcon = Icons.Rounded.PlayArrow,
                    )
                    val solidStyle = settings.uiEffects.style is SolidUi
                    SettingsDropdownItem(
                        title = "Glass effects",
                        description = if (solidStyle) "${settings.uiEffects.label} uses solid panels." else settings.glassEffects.description,
                        current = settings.glassEffects,
                        options = GlassEffects.entries,
                        label = { it.label },
                        onSelect = { viewModel.setGlassEffects(it) },
                        enabled = !solidStyle,
                    )
                }
            }
        }
    }

    if (showPicker) {
        ColorschemePickerDialog(
            selectedId = shown.theme.id,
            onSelect = {
                viewModel.setTheme(it)
                showPicker = false
            },
            onDismiss = { showPicker = false },
        )
    }
}

@Composable
private fun BackdropDropdown(settings: EmulatorSettings, viewModel: MainViewModel) {
    when (settings.uiEffects) {
        UiEffects.PIXEL_ART -> SettingsDropdownItem(
            title = "Backdrop",
            description = settings.pixelBackdrop.description,
            current = settings.pixelBackdrop,
            options = PixelBackdropScene.entries,
            label = { it.label },
            onSelect = { viewModel.setPixelBackdrop(it) },
        )
        UiEffects.RETROWAVE -> SettingsDropdownItem(
            title = "Backdrop",
            description = settings.retrowaveBackdrop.description,
            current = settings.retrowaveBackdrop,
            options = RetrowaveBackdropScene.entries,
            label = { it.label },
            onSelect = { viewModel.setRetrowaveBackdrop(it) },
        )
        UiEffects.XMB -> SettingsDropdownItem(
            title = "Backdrop",
            description = settings.xmbBackdrop.description,
            current = settings.xmbBackdrop,
            options = XmbBackdropScene.entries,
            label = { it.label },
            onSelect = { viewModel.setXmbBackdrop(it) },
        )
        UiEffects.NONE -> SettingsDropdownItem(
            title = "Backdrop",
            description = settings.glassBackdrop.description,
            current = settings.glassBackdrop,
            options = GlassBackdropScene.entries,
            label = { it.label },
            onSelect = { viewModel.setGlassBackdrop(it) },
        )
    }
}

/** The active theme with its palette and the entry point to the dark-only color scheme browser. */
@Composable
private fun CurrentThemeCard(onBrowse: () -> Unit) {
    val info = LocalPhobosTheme.current
    val subtitle = info.theme.tagline ?: if (info.isDark) "Dark theme" else "Light theme"
    Column {
        SectionHeader("Theme")
        SettingsCard {
            Column(Modifier.padding(horizontal = 16.dp, vertical = 10.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Column {
                    Text(info.theme.name, style = MaterialTheme.typography.headlineSmall)
                    Text(subtitle, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
                PaletteStrip(MaterialTheme.colorScheme, info.success, info.warning)
                FilledTonalButton(
                    onClick = onBrowse,
                    shape = pillShape(),
                    modifier = Modifier.fillMaxWidth().focusRing(MaterialTheme.colorScheme.primary, pillShape()),
                ) {
                    Icon(Icons.Rounded.AutoAwesome, contentDescription = null, modifier = Modifier.size(18.dp))
                    Spacer(Modifier.width(8.dp))
                    Text("Browse Color Schemes (${ThemeRegistry.darkThemes.size} dark themes)")
                }
            }
        }
    }
}
