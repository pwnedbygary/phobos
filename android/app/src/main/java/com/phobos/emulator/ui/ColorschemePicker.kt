package com.phobos.emulator.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.ArrowBack
import androidx.compose.material.icons.automirrored.rounded.KeyboardArrowRight
import androidx.compose.material.icons.rounded.Check
import androidx.compose.material.icons.rounded.Clear
import androidx.compose.material.icons.rounded.Close
import androidx.compose.material.icons.rounded.Search
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.phobos.emulator.ui.theme.ThemeRegistry
import com.phobos.emulator.ui.theme.pillShape

/**
 * Full-screen dark-only color scheme browser with a live search field, grouped family rows and
 * four-dot preview pills. Back first returns from a family drill-down, then closes the picker.
 */
@Composable
fun ColorschemePickerDialog(
    selectedId: String,
    onSelect: (String) -> Unit,
    onDismiss: () -> Unit,
) {
    HoldScreensaver()
    var query by remember { mutableStateOf("") }
    var openFamily by remember { mutableStateOf<String?>(null) }
    Dialog(
        onDismissRequest = { if (openFamily != null) openFamily = null else onDismiss() },
        properties = DialogProperties(usePlatformDefaultWidth = false),
    ) {
        Surface(
            modifier = Modifier.fillMaxSize(),
            color = MaterialTheme.colorScheme.background,
            contentColor = MaterialTheme.colorScheme.onBackground,
        ) {
            Column(Modifier.fillMaxSize().safeDrawingPadding().padding(horizontal = 16.dp, vertical = 12.dp)) {
                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                    Text("Color Schemes", style = MaterialTheme.typography.headlineSmall, modifier = Modifier.weight(1f))
                    IconButton(
                        onClick = onDismiss,
                        modifier = Modifier.focusRing(MaterialTheme.colorScheme.primary, CircleShape),
                    ) {
                        Icon(Icons.Rounded.Close, contentDescription = "Close color schemes")
                    }
                }
                Spacer(Modifier.height(8.dp))
                OutlinedTextField(
                    value = query,
                    onValueChange = {
                        query = it
                        if (it.isNotEmpty()) openFamily = null
                    },
                    modifier = Modifier.fillMaxWidth().focusRing(MaterialTheme.colorScheme.primary, MaterialTheme.shapes.medium),
                    singleLine = true,
                    placeholder = { Text("Search...") },
                    leadingIcon = { Icon(Icons.Rounded.Search, contentDescription = null) },
                    trailingIcon = if (query.isNotEmpty()) {
                        {
                            IconButton(
                                onClick = { query = ""; openFamily = null },
                                modifier = Modifier.focusRing(MaterialTheme.colorScheme.primary, CircleShape),
                            ) {
                                Icon(Icons.Rounded.Clear, contentDescription = "Clear search")
                            }
                        }
                    } else null,
                    shape = MaterialTheme.shapes.medium,
                )
                Spacer(Modifier.height(12.dp))
                val family = openFamily?.let { name -> ThemeRegistry.families.firstOrNull { it.name == name } }
                when {
                    query.isNotBlank() -> {
                        val results = ThemeRegistry.search(query)
                        if (results.isEmpty()) {
                            Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                                Text(
                                    "No color schemes match \"$query\"",
                                    style = MaterialTheme.typography.bodyLarge,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                )
                            }
                        } else {
                            LazyColumn(Modifier.fillMaxSize(), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                                items(results, key = { it.id }) { theme ->
                                    ColorSchemeRow(
                                        name = theme.name,
                                        subtitle = listOf(theme.family, theme.tagline)
                                            .filterNotNull()
                                            .filter { it.isNotBlank() }
                                            .distinct()
                                            .joinToString(" · "),
                                        swatch = theme.swatchColors,
                                        selected = theme.id == selectedId,
                                        onClick = { onSelect(theme.id) },
                                    )
                                }
                            }
                        }
                    }
                    family != null && family.themes.size > 1 -> {
                        LazyColumn(Modifier.fillMaxSize(), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                            item(key = "family-back") {
                                FamilyBackRow(family.name) { openFamily = null }
                            }
                            items(family.themes, key = { it.id }) { theme ->
                                ColorSchemeRow(
                                    name = theme.name,
                                    subtitle = theme.tagline ?: theme.family,
                                    swatch = theme.swatchColors,
                                    selected = theme.id == selectedId,
                                    onClick = { onSelect(theme.id) },
                                )
                            }
                        }
                    }
                    else -> {
                        val families = ThemeRegistry.families
                        LazyColumn(Modifier.fillMaxSize(), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                            items(families, key = { it.name }) { item ->
                                if (item.themes.size > 1) {
                                    val representative = item.themes.firstOrNull { it.id == selectedId } ?: item.themes.first()
                                    ColorSchemeRow(
                                        name = item.name,
                                        subtitle = "${item.themes.size} dark variants",
                                        swatch = representative.swatchColors,
                                        selected = item.themes.any { it.id == selectedId },
                                        onClick = { openFamily = item.name },
                                        trailing = {
                                            Row(
                                                verticalAlignment = Alignment.CenterVertically,
                                                horizontalArrangement = Arrangement.spacedBy(2.dp),
                                            ) {
                                                Text(
                                                    "${item.themes.size}",
                                                    style = MaterialTheme.typography.labelLarge,
                                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                                )
                                                Icon(
                                                    Icons.AutoMirrored.Rounded.KeyboardArrowRight,
                                                    contentDescription = null,
                                                    tint = MaterialTheme.colorScheme.onSurfaceVariant,
                                                )
                                            }
                                        },
                                    )
                                } else {
                                    val theme = item.themes.first()
                                    ColorSchemeRow(
                                        name = theme.name,
                                        subtitle = theme.tagline ?: theme.family,
                                        swatch = theme.swatchColors,
                                        selected = theme.id == selectedId,
                                        onClick = { onSelect(theme.id) },
                                    )
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun FamilyBackRow(familyName: String, onClick: () -> Unit) {
    val scheme = MaterialTheme.colorScheme
    val shape = MaterialTheme.shapes.medium
    Surface(
        modifier = Modifier.fillMaxWidth(),
        shape = shape,
        color = scheme.surfaceContainer,
        border = BorderStroke(1.dp, scheme.outlineVariant),
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .defaultMinSize(minHeight = 56.dp)
                .focusRing(scheme.primary, shape)
                .clickable(onClick = onClick)
                .padding(horizontal = 12.dp, vertical = 8.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Icon(Icons.AutoMirrored.Rounded.ArrowBack, contentDescription = "Back to all color schemes", tint = scheme.primary)
            Text(familyName, style = MaterialTheme.typography.titleMedium, color = scheme.onSurface)
            Spacer(Modifier.weight(1f))
            Text("All schemes", style = MaterialTheme.typography.labelLarge, color = scheme.onSurfaceVariant)
        }
    }
}

@Composable
private fun ColorSchemeRow(
    name: String,
    subtitle: String?,
    swatch: List<Color>,
    selected: Boolean,
    onClick: () -> Unit,
    trailing: (@Composable () -> Unit)? = null,
) {
    val scheme = MaterialTheme.colorScheme
    val shape = MaterialTheme.shapes.medium
    val contentColor = if (selected) scheme.onPrimaryContainer else scheme.onSurface
    val secondaryColor = if (selected) scheme.onPrimaryContainer.copy(alpha = 0.8f) else scheme.onSurfaceVariant
    val ringColor = if (selected) scheme.onPrimaryContainer else scheme.primary
    Surface(
        modifier = Modifier.fillMaxWidth(),
        shape = shape,
        color = if (selected) scheme.primaryContainer else scheme.surfaceContainer,
        border = BorderStroke(if (selected) 2.dp else 1.dp, if (selected) scheme.primary else scheme.outlineVariant),
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .defaultMinSize(minHeight = 56.dp)
                .focusRing(ringColor, shape)
                .clickable(onClick = onClick)
                .padding(horizontal = 12.dp, vertical = 8.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            SwatchPill(swatch)
            Column(Modifier.weight(1f)) {
                Text(
                    name,
                    style = MaterialTheme.typography.titleMedium,
                    color = contentColor,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
                if (!subtitle.isNullOrBlank()) {
                    Text(
                        subtitle,
                        style = MaterialTheme.typography.bodySmall,
                        color = secondaryColor,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
            }
            if (selected && trailing == null) {
                Icon(Icons.Rounded.Check, contentDescription = "Selected", tint = contentColor)
            }
            trailing?.invoke()
        }
    }
}

@Composable
private fun SwatchPill(colors: List<Color>) {
    val scheme = MaterialTheme.colorScheme
    Surface(
        shape = pillShape(),
        color = scheme.surfaceContainerLowest,
        border = BorderStroke(1.dp, scheme.outlineVariant),
    ) {
        Row(
            modifier = Modifier.padding(horizontal = 8.dp, vertical = 6.dp),
            horizontalArrangement = Arrangement.spacedBy(4.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            repeat(4) { index ->
                Box(
                    Modifier
                        .size(10.dp)
                        .clip(CircleShape)
                        .background(colors.getOrElse(index) { scheme.primary }),
                )
            }
        }
    }
}
