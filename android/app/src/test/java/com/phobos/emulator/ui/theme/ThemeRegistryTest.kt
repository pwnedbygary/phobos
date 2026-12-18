package com.phobos.emulator.ui.theme

import com.phobos.emulator.data.EmulatorSettings
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ThemeRegistryTest {

    private val kept = mapOf(
        "phobos" to "Phobos", "synthwave_84" to "Synthwave '84", "laserwave" to "LaserWave",
        "shades_of_purple" to "Shades of Purple", "rose_pine_dawn" to "Rosé Pine Dawn", "ayu_dark" to "Ayu Dark",
        "night_owl" to "Night Owl", "kanagawa" to "Kanagawa", "rose_pine" to "Rosé Pine",
        "everforest_dark" to "Everforest Dark", "gruvbox_dark" to "Gruvbox Dark", "monokai" to "Monokai",
        "dracula" to "Dracula",
    )

    @Test
    fun idsAreUniqueAndGroupsArePopulated() {
        val ids = ThemeRegistry.all.map { it.id }
        assertEquals(ids.distinct(), ids)
        ThemeGroup.entries.forEach { group -> assertTrue(group.name, ThemeRegistry.all.any { it.group == group }) }
    }

    @Test
    fun theThirteenKeptThemesUnderTheirStoredIdsRemainFindable() {
        // The IDs players' settings store them by: one renamed would read as Phobos, and be stored as Phobos at the
        // next start. The library has grown beyond these, but all thirteen keep their old IDs and names.
        for ((id, name) in kept) {
            val theme = ThemeRegistry.find(id)
            assertEquals("$id stays registered", id, theme.id)
            assertEquals("$id keeps its name", name, theme.name)
        }
    }

    @Test
    fun rosePineDawnIsTheOneLightTheme() {
        assertEquals(listOf("Rosé Pine Dawn"), ThemeRegistry.all.filterNot { it.isDark }.map { it.name })
    }

    @Test
    fun theLibraryHasAtLeastSixtyDarkSchemesAndEveryAddedOneIsDark() {
        assertTrue("dark themes: ${ThemeRegistry.darkThemes.size}", ThemeRegistry.darkThemes.size >= 60)
        assertTrue(ThemeRegistry.darkThemes.all { it.isDark && it.palette.isDark && it.colors.scheme.background != it.colors.scheme.onBackground })
        val added = ThemeRegistry.all.filter { it.id !in kept.keys }
        assertTrue("added themes: ${added.size}", added.size >= 55)
        assertTrue("all added themes are in the Dark group", added.all { it.group == ThemeGroup.DARK })
        assertTrue("all added palettes are dark", added.all { it.isDark && it.palette.isDark })
        assertEquals("Catppuccin Mocha is kept backward-compatible", "catppuccin_mocha", ThemeRegistry.find("catppuccin_mocha").id)
    }

    @Test
    fun everyDarkSchemeHasFourDistinctSwatchColors() {
        val failures = ThemeRegistry.darkThemes.filter { it.swatchColors.size != 4 || it.swatchColors.distinct().size != 4 }
        assertTrue(failures.joinToString { it.name }, failures.isEmpty())
    }

    @Test
    fun familiesGroupDarkThemesWithPhobosFirst() {
        val families = ThemeRegistry.families
        assertEquals("Phobos", families.first().name)
        assertTrue(families.flatMap { it.themes }.all { it.isDark })
        assertEquals(
            ThemeRegistry.darkThemes.map { it.id }.toSet(),
            families.flatMap { it.themes }.map { it.id }.toSet(),
        )
        assertEquals(families.size, families.map { it.name }.distinct().size)
        assertEquals(10, families.first { it.name == "Catppuccin" }.size)
        assertEquals(3, families.first { it.name == "Tokyo Night" }.size)
        assertEquals(3, families.first { it.name == "Everforest" }.size)
        assertEquals(4, families.first { it.name == "Nightfox" }.size)
    }

    @Test
    fun searchCoversNameFamilyTaglineAndKeywords() {
        assertEquals(ThemeRegistry.darkThemes.size, ThemeRegistry.search("").size)
        assertEquals(ThemeRegistry.darkThemes.size, ThemeRegistry.search("   ").size)
        val catppuccin = ThemeRegistry.search("catppuccin")
        assertEquals(10, catppuccin.size)
        assertTrue(catppuccin.all { it.isDark && it.family == "Catppuccin" })
        assertEquals("mocha_mauve", ThemeRegistry.search("mocha mauve").first().id)
        assertEquals("phobos", ThemeRegistry.search("mars orange").first().id)
        assertTrue(ThemeRegistry.search("tokyo").all { it.family == "Tokyo Night" })
        assertTrue(ThemeRegistry.search("linux").isNotEmpty())
        assertTrue(ThemeRegistry.search("no-such-scheme").isEmpty())
        assertTrue(ThemeRegistry.search("rose").none { it.id == "rose_pine_dawn" })
    }

    @Test
    fun phobosIsTheDefaultAndWhatRemovedOrUnknownIdsAre() {
        assertEquals("phobos", EmulatorSettings().themeId)
        for (id in listOf("system", "one_light", "tokyo_night_day", "no_such_theme", "")) {
            assertEquals(id, "phobos", ThemeRegistry.find(id).id)
        }
    }

    @Test
    fun phobosWearsTheWebsitesColorsMarsOrangeLeading() {
        // The website's stylesheet: deep space, its text and muted text; Mars orange, then violet and gold.
        val p = ThemeRegistry.find("phobos").palette
        assertEquals(listOf(0xFF07050F, 0xFFEFEAFF, 0xFFB4A9D8), listOf(p.background, p.foreground, p.subtle))
        assertEquals(listOf(0xFFFF5A1F, 0xFF8B6CF0, 0xFFF2B84B), listOf(p.primary, p.secondary, p.tertiary))
    }

    @Test
    fun synthwave84LeadsWithItsCoralAndLaserWaveTakesItsNeonColors() {
        // Synthwave '84's published colors, its neon pink leading, are all LaserWave's; Synthwave '84 has them too,
        // but led by its sunset coral.
        val neon = Palette(
            isDark = true, background = 0xFF262335, foreground = 0xFFFFFFFF,
            primary = 0xFFFF7EDB, secondary = 0xFF36F9F6, tertiary = 0xFFFEDE5D,
            error = 0xFFFE4450, success = 0xFF72F1B8, warning = 0xFFFF8B39,
            raised = 0xFF463465, backgroundAlt = 0xFF171520, muted = 0xFF848BBD,
        )
        assertEquals(neon, ThemeRegistry.find("laserwave").palette)
        assertEquals(neon.copy(primary = 0xFFF97E72), ThemeRegistry.find("synthwave_84").palette)
    }
}
