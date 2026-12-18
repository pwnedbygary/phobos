package com.phobos.emulator.ui.theme

import androidx.compose.ui.graphics.Color

enum class ThemeGroup(val title: String) {
    PHOBOS("Phobos"),
    DARK("Dark"),
    LIGHT("Light"),
    RETROWAVE("Retrowave"),
}

/** Four distinct signature tones from [palette] for the picker's 4-dot pill preview. */
fun swatchColorsOf(palette: Palette): List<Color> {
    val tones = listOf(palette.primary, palette.secondary, palette.tertiary, palette.warning, palette.success, palette.error).map(::Color)
    val distinct = tones.distinct()
    return (distinct + tones).take(4)
}

/** A selectable theme: one palette, dark or light. */
class AppTheme(
    val id: String,
    val name: String,
    val group: ThemeGroup,
    val palette: Palette,
    val tagline: String? = null,
    val family: String = name,
    val keywords: List<String> = emptyList(),
    val swatchColors: List<Color> = swatchColorsOf(palette),
) {
    val isDark: Boolean get() = palette.isDark

    val colors: ThemeColors by lazy { SchemeBuilder.build(palette) }
}

/** A family of dark color schemes that share a lineage (for example Catppuccin's ten variants). */
data class ThemeFamily(val name: String, val themes: List<AppTheme>) {
    val size: Int get() = themes.size
}

object ThemeRegistry {
    const val DEFAULT_ID = "phobos"

    val all: List<AppTheme> = listOf(
        AppTheme(
            DEFAULT_ID, "Phobos", ThemeGroup.PHOBOS, Palettes.Phobos,
            tagline = "Mars orange and violet on deep space",
            keywords = listOf("default", "mars", "orange", "violet", "deep space"),
        ),

        dark("dracula", "Dracula", Palettes.Dracula, tagline = "Vampire blues and purples on dark slate", keywords = listOf("purple", "pink", "cyan", "classic")),
        dark("monokai", "Monokai", Palettes.Monokai, family = "Monokai", tagline = "Lime and cyan on warm charcoal", keywords = listOf("green", "cyan", "classic", "editor")),
        dark("gruvbox_dark", "Gruvbox Dark", Palettes.GruvboxDark, family = "Gruvbox", tagline = "Retro warm earth tones on dark charcoal", keywords = listOf("retro", "orange", "green", "warm")),
        dark("ayu_dark", "Ayu Dark", Palettes.AyuDark, family = "Ayu", tagline = "Golden amber and ocean blue on midnight", keywords = listOf("amber", "blue", "gold", "classic")),
        dark("night_owl", "Night Owl", Palettes.NightOwl, tagline = "Deep blue night sky with pastel accents", keywords = listOf("blue", "pastel", "night")),
        dark("rose_pine", "Rosé Pine", Palettes.RosePine, family = "Rosé Pine", tagline = "Soft rose and lavender on muted pine", keywords = listOf("rose", "lavender", "pastel")),
        dark("everforest_dark", "Everforest Dark", Palettes.EverforestDark, family = "Everforest", tagline = "Forest greens and warm stone on soft dark", keywords = listOf("green", "forest", "nature")),
        dark("kanagawa", "Kanagawa", Palettes.Kanagawa, family = "Kanagawa", tagline = "Ink wash blues and gold on sumi charcoal", keywords = listOf("ink", "blue", "gold", "japan")),

        AppTheme("rose_pine_dawn", "Rosé Pine Dawn", ThemeGroup.LIGHT, Palettes.RosePineDawn),

        AppTheme("synthwave_84", "Synthwave '84", ThemeGroup.RETROWAVE, Palettes.Synthwave84),
        AppTheme("laserwave", "LaserWave", ThemeGroup.RETROWAVE, Palettes.LaserWave),
        AppTheme("shades_of_purple", "Shades of Purple", ThemeGroup.RETROWAVE, Palettes.ShadesOfPurple),

        // Community palette collection — strictly dark entries.
        dark("adw", "ADW", DarkPalettes.Adw, family = "ADW", tagline = "Adwaita's bold GNOME accents on graphite", keywords = listOf("linux", "gnome", "adwaita", "red")),
        dark("adw_green", "ADW-green", DarkPalettes.AdwGreen, family = "ADW", tagline = "Adwaita with a fresh sprout green lead", keywords = listOf("linux", "gnome", "adwaita", "green")),
        dark("alpenglow", "Alpenglow", DarkPalettes.Alpenglow, tagline = "Mountain sunset coral and violet afterglow", keywords = listOf("sunset", "coral", "violet", "community")),
        dark("atuel", "Atuel", DarkPalettes.Atuel, tagline = "Iridescent orchid and rose over deep plum", keywords = listOf("purple", "pink", "cyan", "community")),
        dark("aura", "Aura", DarkPalettes.Aura, tagline = "Soft violet aura with glowing mint and gold", keywords = listOf("purple", "mint", "gold", "community")),
        dark("ayu_mirage", "Ayu Mirage", DarkPalettes.AyuMirage, family = "Ayu", tagline = "Ayu's warm amber softened for hazy nights", keywords = listOf("amber", "blue", "classic")),
        dark("birds_of_paradise", "Birds of Paradise", DarkPalettes.BirdsOfParadise, tagline = "Tropical orange and emerald on stormy ink", keywords = listOf("orange", "green", "tropical", "community")),
        dark("breeze", "Breeze", DarkPalettes.Breeze, tagline = "KDE Breeze blue and violet on slate", keywords = listOf("linux", "kde", "blue", "purple")),

        // Catppuccin dark family (Mocha, Macchiato, Frappé and Mocha accent variants).
        dark("catppuccin_mocha", "Catppuccin Mocha", DarkPalettes.CatppuccinMocha, family = "Catppuccin", tagline = "Pastel mauve and soft sky on deep mocha", keywords = listOf("catppuccin", "mocha", "pastel", "mauve", "linux")),
        dark("catppuccin_macchiato", "Catppuccin Macchiato", DarkPalettes.CatppuccinMacchiato, family = "Catppuccin", tagline = "Pastel lavender and teal on creamy espresso", keywords = listOf("catppuccin", "macchiato", "pastel", "lavender")),
        dark("catppuccin_frappe", "Catppuccin Frappé", DarkPalettes.CatppuccinFrappe, family = "Catppuccin", tagline = "Soft lilac and aqua on muted cappuccino", keywords = listOf("catppuccin", "frappe", "pastel", "lilac")),
        dark("mocha_mauve", "Mocha Mauve", DarkPalettes.MochaMauve, family = "Catppuccin", tagline = "Catppuccin Mocha led by classic mauve", keywords = listOf("catppuccin", "mocha", "mauve", "pastel")),
        dark("mocha_peach", "Mocha Peach", DarkPalettes.MochaPeach, family = "Catppuccin", tagline = "Catppuccin Mocha led by warm peach", keywords = listOf("catppuccin", "mocha", "peach", "pastel")),
        dark("mocha_teal", "Mocha Teal", DarkPalettes.MochaTeal, family = "Catppuccin", tagline = "Catppuccin Mocha led by cool teal", keywords = listOf("catppuccin", "mocha", "teal", "pastel")),
        dark("mocha_pink", "Mocha Pink", DarkPalettes.MochaPink, family = "Catppuccin", tagline = "Catppuccin Mocha led by blush pink", keywords = listOf("catppuccin", "mocha", "pink", "pastel")),
        dark("mocha_sky", "Mocha Sky", DarkPalettes.MochaSky, family = "Catppuccin", tagline = "Catppuccin Mocha led by clear sky blue", keywords = listOf("catppuccin", "mocha", "sky", "blue", "pastel")),
        dark("mocha_green", "Mocha Green", DarkPalettes.MochaGreen, family = "Catppuccin", tagline = "Catppuccin Mocha led by fresh green", keywords = listOf("catppuccin", "mocha", "green", "pastel")),
        dark("mocha_flamingo", "Mocha Flamingo", DarkPalettes.MochaFlamingo, family = "Catppuccin", tagline = "Catppuccin Mocha led by soft flamingo", keywords = listOf("catppuccin", "mocha", "flamingo", "pastel")),

        dark("cherry_blossom", "Cherry Blossom", DarkPalettes.CherryBlossom, tagline = "Nighttime sakura pink and lilac", keywords = listOf("pink", "sakura", "flower", "community")),
        dark("chocolatada", "Chocolatada", DarkPalettes.Chocolatada, tagline = "Hot chocolate, caramel and sea salt", keywords = listOf("brown", "warm", "caramel", "community")),
        dark("coral_and_sea", "Coral and Sea", DarkPalettes.CoralAndSea, tagline = "Coral reef orange against deep sea teal", keywords = listOf("coral", "teal", "ocean", "community")),
        dark("cream_dark", "Cream Dark", DarkPalettes.CreamDark, family = "Cream", tagline = "Creamy parchment tones on charred oak", keywords = listOf("cream", "warm", "beige", "community")),
        dark("cream_espresso", "Cream Espresso", DarkPalettes.CreamEspresso, family = "Cream", tagline = "Rich espresso brown with cream and sage", keywords = listOf("cream", "espresso", "brown", "coffee", "community")),
        dark("cyberpunk", "Cyberpunk", DarkPalettes.Cyberpunk, family = "Cyberpunk", tagline = "Neon magenta and cyan on midnight violet", keywords = listOf("neon", "pink", "cyan", "synth", "community")),
        dark("cyberpunk_scarlet", "Cyberpunk Scarlet", DarkPalettes.CyberpunkScarlet, family = "Cyberpunk", tagline = "Scarlet neon burning over black cherry", keywords = listOf("neon", "red", "scarlet", "synth", "community")),
        dark("doomed", "Doomed", DarkPalettes.Doomed, tagline = "Charcoal with crimson and acid violet", keywords = listOf("red", "purple", "green", "doom", "community")),
        dark("everdeer", "Everdeer", DarkPalettes.Everdeer, tagline = "Mossy emerald forest with clear sky blue", keywords = listOf("green", "forest", "nature", "community")),
        dark("everforest_dark_hard", "Everforest Dark Hard", DarkPalettes.EverforestDarkHard, family = "Everforest", tagline = "Everforest with deeper contrast for late nights", keywords = listOf("green", "forest", "nature", "hard")),
        dark("everforest_dark_soft", "Everforest Dark Soft", DarkPalettes.EverforestDarkSoft, family = "Everforest", tagline = "Everforest with gentler foreground contrast", keywords = listOf("green", "forest", "nature", "soft")),
        dark("fen", "Fen", DarkPalettes.Fen, tagline = "Cool blue-violet fenland twilight", keywords = listOf("blue", "purple", "cool", "community")),
        dark("flexoki_dark", "Flexoki Dark", DarkPalettes.FlexokiDark, tagline = "Inky warm black with papery earth accents", keywords = listOf("ink", "warm", "paper", "editor")),
        dark("frutilla", "Frutilla", DarkPalettes.Frutilla, tagline = "Strawberry pink and mint on berry dark", keywords = listOf("pink", "strawberry", "mint", "community")),
        dark("garnet", "Garnet", DarkPalettes.Garnet, tagline = "Deep garnet red with amber and amethyst", keywords = listOf("red", "amber", "purple", "gem", "community")),

        // Classic Linux and open-source dark themes.
        dark("nord", "Nord", DarkPalettes.Nord, family = "Nord", tagline = "Arctic blue-grey with frost and aurora accents", keywords = listOf("linux", "arctic", "blue", "classic")),
        dark("nord_polar", "Nord Polar", DarkPalettes.NordPolar, family = "Nord", tagline = "Nord's icy palette on darker polar night", keywords = listOf("linux", "arctic", "blue", "dark")),
        dark("tokyo_night", "Tokyo Night", DarkPalettes.TokyoNight, family = "Tokyo Night", tagline = "Neon city blue and violet after midnight", keywords = listOf("linux", "blue", "purple", "night", "classic")),
        dark("tokyo_night_storm", "Tokyo Night Storm", DarkPalettes.TokyoNightStorm, family = "Tokyo Night", tagline = "Tokyo Night lifted into stormy blue-grey", keywords = listOf("linux", "blue", "purple", "storm", "classic")),
        dark("tokyo_night_moon", "Tokyo Night Moon", DarkPalettes.TokyoNightMoon, family = "Tokyo Night", tagline = "Tokyo Night softened under moonlight", keywords = listOf("linux", "blue", "purple", "moon", "classic")),
        dark("gruvbox_dark_hard", "Gruvbox Dark Hard", DarkPalettes.GruvboxDarkHard, family = "Gruvbox", tagline = "Gruvbox's warm retro palette at higher contrast", keywords = listOf("linux", "retro", "orange", "hard", "classic")),
        dark("gruvbox_dark_soft", "Gruvbox Dark Soft", DarkPalettes.GruvboxDarkSoft, family = "Gruvbox", tagline = "Gruvbox's warm retro palette with softer edges", keywords = listOf("linux", "retro", "orange", "soft", "classic")),
        dark("kanagawa_dragon", "Kanagawa Dragon", DarkPalettes.KanagawaDragon, family = "Kanagawa", tagline = "Kanagawa's ink tones in deep dragon black", keywords = listOf("linux", "ink", "japan", "dragon", "classic")),
        dark("rose_pine_moon", "Rosé Pine Moon", DarkPalettes.RosePineMoon, family = "Rosé Pine", tagline = "Rosé Pine's pastel botanicals under moonlight", keywords = listOf("linux", "rose", "lavender", "moon", "classic")),
        dark("solarized_dark", "Solarized Dark", DarkPalettes.SolarizedDark, tagline = "Precision-tuned teal dark with solar accents", keywords = listOf("linux", "teal", "classic", "precision")),
        dark("one_dark", "One Dark", DarkPalettes.OneDark, tagline = "Atom's balanced charcoal with soft syntax colors", keywords = listOf("linux", "editor", "blue", "classic")),
        dark("monokai_pro", "Monokai Pro", DarkPalettes.MonokaiPro, family = "Monokai", tagline = "Monokai Pro's warm charcoal and sunset accents", keywords = listOf("linux", "editor", "yellow", "classic")),
        dark("material_ocean", "Material Ocean", DarkPalettes.MaterialOcean, tagline = "Material Design's deep ocean blues", keywords = listOf("linux", "material", "blue", "ocean", "classic")),
        dark("oxocarbon_dark", "Oxocarbon Dark", DarkPalettes.OxocarbonDark, tagline = "IBM Carbon's monochrome grid with neon cyan", keywords = listOf("linux", "ibm", "carbon", "cyan")),
        dark("poimandres", "Poimandres", DarkPalettes.Poimandres, tagline = "Cool arctic blue and mint on ink blue", keywords = listOf("linux", "blue", "mint", "editor")),
        dark("vesper", "Vesper", DarkPalettes.Vesper, tagline = "Minimal monochrome with warm peach highlight", keywords = listOf("linux", "minimal", "peach", "mono")),
        dark("nightfox", "Nightfox", DarkPalettes.Nightfox, family = "Nightfox", tagline = "Fox's midnight blue with muted jewel accents", keywords = listOf("linux", "fox", "blue", "night", "classic")),
        dark("carbonfox", "Carbonfox", DarkPalettes.Carbonfox, family = "Nightfox", tagline = "Nightfox trimmed in carbon black and neon", keywords = listOf("linux", "fox", "carbon", "night")),
        dark("duskfox", "Duskfox", DarkPalettes.Duskfox, family = "Nightfox", tagline = "Nightfox at dusky violet twilight", keywords = listOf("linux", "fox", "dusk", "purple", "night")),
        dark("terafox", "Terafox", DarkPalettes.Terafox, family = "Nightfox", tagline = "Nightfox in deep teal forest shadows", keywords = listOf("linux", "fox", "teal", "night")),
        dark("horizon_dark", "Horizon Dark", DarkPalettes.HorizonDark, tagline = "Warm horizon coral over dusky navy", keywords = listOf("linux", "coral", "navy", "warm")),
        dark("sonokai", "Sonokai", DarkPalettes.Sonokai, tagline = "Vibrant crimson and green on smoky charcoal", keywords = listOf("linux", "red", "green", "editor")),
        dark("palenight", "Palenight", DarkPalettes.Palenight, tagline = "Material Palenight's deep indigo and violet", keywords = listOf("linux", "material", "indigo", "purple", "classic")),
        dark("eldritch", "Eldritch", DarkPalettes.Eldritch, tagline = "Abyssal violet with eerie green and cyan", keywords = listOf("linux", "purple", "green", "eldritch")),
        dark("moonfly", "Moonfly", DarkPalettes.Moonfly, tagline = "Moonlit slate with periwinkle and teal", keywords = listOf("linux", "blue", "teal", "moon")),
        dark("zenburn", "Zenburn", DarkPalettes.Zenburn, tagline = "Low-contrast warm grey from the classic Vim era", keywords = listOf("linux", "vim", "grey", "classic", "retro")),
        dark("cobalt2", "Cobalt2", DarkPalettes.Cobalt2, tagline = "Cobalt blue with vivid yellow and cyan", keywords = listOf("linux", "blue", "yellow", "classic")),
        dark("tomorrow_night", "Tomorrow Night", DarkPalettes.TomorrowNight, tagline = "Tomorrow's calm charcoal with muted pastels", keywords = listOf("linux", "charcoal", "pastel", "classic")),
        dark("jellybeans", "Jellybeans", DarkPalettes.Jellybeans, tagline = "Sweet muted blues and greens on ink black", keywords = listOf("linux", "vim", "blue", "green", "classic")),
    )

    private val byId = all.associateBy { it.id }

    /** Every dark theme, for the dark-only color scheme picker. */
    val darkThemes: List<AppTheme> = all.filter { it.isDark }

    /** Dark themes grouped by [AppTheme.family], Phobos first and then alphabetical. */
    val families: List<ThemeFamily> = darkThemes
        .groupBy { it.family }
        .map { (name, themes) -> ThemeFamily(name, themes) }
        .sortedWith(compareBy({ it.name != "Phobos" }, { it.name.lowercase() }))

    /** The theme with [id]; unknown ids (System and the other themes since removed among them) are Phobos. */
    fun find(id: String): AppTheme = byId[id] ?: byId.getValue(DEFAULT_ID)

    /** Dark themes matching [query] by name, family, tagline or keywords; all dark themes when blank. */
    fun search(query: String): List<AppTheme> {
        val needle = query.trim().lowercase()
        if (needle.isEmpty()) return darkThemes
        return darkThemes.filter { theme ->
            theme.name.lowercase().contains(needle) ||
                theme.family.lowercase().contains(needle) ||
                theme.tagline.orEmpty().lowercase().contains(needle) ||
                theme.keywords.any { it.lowercase().contains(needle) }
        }
    }

    private fun dark(
        id: String,
        name: String,
        palette: Palette,
        family: String = name,
        tagline: String? = null,
        keywords: List<String> = emptyList(),
    ) = AppTheme(id, name, ThemeGroup.DARK, palette, tagline, family, keywords)
}
