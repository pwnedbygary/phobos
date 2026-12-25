package com.phobos.emulator.ui.theme

import androidx.compose.material3.ColorScheme
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.toArgb
import com.phobos.emulator.data.GlassEffects
import com.phobos.emulator.data.XmbBackdropScene
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.Locale
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.roundToInt

/**
 * WCAG checks for the glass look, measured on the composited 8-bit colors the screen shows rather
 * than on opaque roles. Covers every registered theme's palette, each over every scene (the glows, the
 * aurora and the mesh, Retrowave's sunset and night city, and the XMB waves and deep waves), at each Glass effects level.
 * Backdrops are sampled more finely than the app's own search: every glow at every tenth of its strength in every
 * combination, and the drawn scenes across their gradients. The dock, which pages scroll under, is checked over greys and
 * hues across the whole range rather than over the backdrop alone.
 */
class GlassContrastTest {

    private class Variant(val name: String, val scheme: ColorScheme, val success: Color, val warning: Color, val isDark: Boolean) {
        fun style(scene: GlassScene, level: GlassEffects) = GlassStyle.of(scheme, success, warning, isDark, scene, level)

        val bodyColors = intArrayOf(scheme.onSurface.toArgb(), scheme.onSurfaceVariant.toArgb(), scheme.primary.toArgb())
        val accentColors = bodyColors + intArrayOf(
            scheme.secondary.toArgb(), scheme.tertiary.toArgb(), scheme.error.toArgb(), success.toArgb(), warning.toArgb(),
        )
        val screenColors = intArrayOf(scheme.onBackground.toArgb(), scheme.onSurfaceVariant.toArgb(), scheme.primary.toArgb())
        val primary = scheme.primary.toArgb()
        val container = scheme.surfaceContainer.toArgb()
        val background = scheme.background.toArgb()
        val tile = libraryTileFill(scheme, isDark).toArgb()
        val nameColor = scheme.onSurface.toArgb()
    }

    private class DockFill(val content: Int, val where: Int, val fill: Int)

    private val variants: List<Variant> = ThemeRegistry.all.map { theme ->
        theme.colors.let { c -> Variant(theme.name, c.scheme, c.success, c.warning, theme.isDark) }
    }

    private fun check(
        failures: MutableList<String>,
        v: Variant, scene: GlassScene, level: GlassEffects,
        foreground: Int, background: Int, minimum: Double,
        role: String, kind: String, where: String, backdrop: Int,
    ) {
        val ratio = contrast(foreground, background)
        if (ratio < minimum) {
            failures += "${v.name} over the ${label(scene)}, $level: $role on a $kind$where over ${hex(backdrop)} is ${fmt(ratio)}:1, needs $minimum:1"
        }
    }

    @Test
    fun panelTextReachesAaOverEveryBackdrop() = assertAll { v, scene, level, failures ->
        val style = cachedStyle(v, scene, level)
        val backdrops = cachedPanelBackdrops(v, scene, level)
        val panelPaint = paint(style.panelAlpha)
        val accentPaint = paint(style.accentPanelAlpha)
        val glossPaint = paint(style.glossAlpha)
        val shadePaint = paint(style.shadeAlpha)
        for (kindIndex in 0..1) {
            val kind = if (kindIndex == 0) "panel" else "accent panel"
            val alpha = if (kindIndex == 0) panelPaint else accentPaint
            val roles = if (kindIndex == 0) BODY_ROLES else ACCENT_ROLES
            val colors = if (kindIndex == 0) v.bodyColors else v.accentColors
            for (backdrop in backdrops) {
                val fill = composite(v.container, backdrop, alpha)
                for (lit in 0..2) {
                    val background = when (lit) {
                        0 -> fill
                        1 -> composite(WHITE, fill, glossPaint)
                        else -> composite(BLACK, fill, shadePaint)
                    }
                    val where = when (lit) {
                        0 -> ""
                        1 -> " under the gloss"
                        else -> " under the shade"
                    }
                    for (i in roles.indices) {
                        check(failures, v, scene, level, colors[i], background, 4.5, roles[i], kind, where, backdrop)
                    }
                }
            }
        }
    }

    @Test
    fun libraryTileNamesReachAaOverEveryBackdrop() = assertAll { v, scene, level, failures ->
        val style = cachedStyle(v, scene, level)
        val panelPaint = paint(style.panelAlpha)
        val glossPaint = paint(style.glossAlpha)
        val shadePaint = paint(style.shadeAlpha)
        for (backdrop in cachedPanelBackdrops(v, scene, level)) {
            val fill = composite(v.tile, backdrop, panelPaint)
            for (lit in 0..2) {
                val background = when (lit) {
                    0 -> fill
                    1 -> composite(WHITE, fill, glossPaint)
                    else -> composite(BLACK, fill, shadePaint)
                }
                val where = when (lit) {
                    0 -> ""
                    1 -> " under the gloss"
                    else -> " under the shade"
                }
                check(failures, v, scene, level, v.nameColor, background, 4.5, "onSurface", "Library tile", where, backdrop)
            }
        }
    }

    @Test
    fun screenTextReachesAaOverTheGlows() = assertAll { v, scene, level, failures ->
        if (scene != GlassScene.GLOWS) return@assertAll
        val style = cachedStyle(v, GlassScene.GLOWS, level)
        val shadowReach = style.shadowAlpha * SHADOW_REACH
        for (backdrop in cachedGlowBackdrops(v, level)) {
            for (lit in 0..1) {
                val background = if (lit == 0) backdrop else composite(BLACK, backdrop, shadowReach)
                for (i in SCREEN_ROLES.indices) {
                    val ratio = contrast(v.screenColors[i], background)
                    if (ratio < 4.5) {
                        failures += "${v.name} over the ${label(scene)}, $level: ${SCREEN_ROLES[i]} on the backdrop ${hex(background)} is ${fmt(ratio)}:1, needs 4.5:1"
                    }
                }
            }
        }
    }

    @Test
    fun sceneTextReachesAaOnItsPlate() = assertAll { v, scene, level, failures ->
        if (scene == GlassScene.GLOWS) return@assertAll
        val style = cachedStyle(v, scene, level)
        val platePaint = paint(style.backdropPlateAlpha)
        for (backdrop in cachedSceneColors(v, scene)) {
            val plate = composite(v.background, backdrop, platePaint)
            for (i in SCREEN_ROLES.indices) {
                val ratio = contrast(v.screenColors[i], plate)
                if (ratio < 4.5) {
                    failures += "${v.name} over the ${label(scene)}, $level: ${SCREEN_ROLES[i]} on the backdrop plate over ${hex(backdrop)} is ${fmt(ratio)}:1, needs 4.5:1"
                }
            }
        }
    }

    @Test
    fun topBarStandsOutFromTheAurora() {
        // The top bar is see-through until content scrolls under it: its title and icons, a checked one in primary, (3:1) over the aurora's upper bands.
        val failures = variants.flatMap { v ->
            val stops = AuroraColors(v.scheme, v.isDark).stops.map(::argb)
            val upper = (0..8).map { lerp(stops[0], stops[1], it / 8.0) }
            listOf("onSurface" to v.scheme.onSurface, "onSurfaceVariant" to v.scheme.onSurfaceVariant, "primary" to v.scheme.primary).flatMap { (role, color) ->
                upper.mapNotNull { backdrop ->
                    val ratio = contrast(color.toArgb(), backdrop)
                    if (ratio >= 3.0) null else "${v.name}: $role in the top bar over the aurora ${hex(backdrop)} is ${fmt(ratio)}:1, needs 3.0:1"
                }
            }
        }
        assertTrue("${failures.size} failures\n" + failures.take(25).joinToString("\n"), failures.isEmpty())
    }

    @Test
    fun dockLabelsReachAaOverAnythingScrollingUnder() = assertAll { v, scene, level, failures ->
        val labels = arrayOf("onSurface", "onSurfaceVariant")
        val colors = intArrayOf(v.nameColor, v.scheme.onSurfaceVariant.toArgb())
        for (dock in cachedDockFills(v, scene, level)) {
            for (i in labels.indices) {
                val ratio = contrast(colors[i], dock.fill)
                if (ratio < 4.5) {
                    val where = when (dock.where) {
                        0 -> " over ${hex(dock.content)}"
                        1 -> " under the gloss over ${hex(dock.content)}"
                        else -> " under the shade over ${hex(dock.content)}"
                    }
                    failures += "${v.name} over the ${label(scene)}, $level: ${labels[i]} on the dock$where is ${fmt(ratio)}:1, needs 4.5:1"
                }
            }
        }
    }

    @Test
    fun dockSelectionKeepsItsIconVisible() = assertAll { v, scene, level, failures ->
        val style = cachedStyle(v, scene, level)
        val indicatorPaint = paint(style.indicatorAlpha)
        for (dock in cachedDockFills(v, scene, level)) {
            val background = composite(v.primary, dock.fill, indicatorPaint)
            val ratio = contrast(v.primary, background)
            if (ratio < 3.0) {
                val where = when (dock.where) {
                    0 -> " over ${hex(dock.content)}"
                    1 -> " under the gloss over ${hex(dock.content)}"
                    else -> " under the shade over ${hex(dock.content)}"
                }
                failures += "${v.name} over the ${label(scene)}, $level: primary icon on the dock's pill$where is ${fmt(ratio)}:1, needs 3.0:1"
            }
        }
    }

    @Test
    fun glowsStayNearTheBackgroundsLuminance() {
        val failures = variants.flatMap { v ->
            val background = luminance(v.background)
            cachedStyle(v, GlassScene.GLOWS, GlassEffects.FULL).glows.mapNotNull { glow ->
                val l = luminance(glow.color.toArgb())
                val ceiling = if (v.isDark) max(background, DARK_GLOW_LUMINANCE) else background
                if (l <= ceiling + LUMINANCE_ROUNDING) null
                else "${v.name}: glow ${hex(glow.color.toArgb())} has luminance ${fmt(l)}, above ${fmt(ceiling)}"
            }
        }
        assertTrue(failures.joinToString("\n"), failures.isEmpty())
    }

    @Test
    fun valuesStayInRange() {
        val failures = variants.flatMap { v ->
            GlassScene.entries.flatMap { scene -> GlassEffects.entries.map { scene to it } }.mapNotNull { (scene, level) ->
                val style = cachedStyle(v, scene, level)
                val floor = when (level) {
                    GlassEffects.FULL -> 0.6f
                    GlassEffects.SUBTLE -> 0.8f
                    GlassEffects.OFF -> 1f
                }
                val flat = level != GlassEffects.OFF ||
                    (style.glossAlpha == 0f && style.shadeAlpha == 0f && style.shadowAlpha == 0f && style.glows.all { it.alpha == 0f })
                val problems = listOfNotNull(
                    "panel alpha ${style.panelAlpha} below the $level floor".takeUnless { style.panelAlpha in floor..1f },
                    "dock alpha ${style.dockAlpha} below the $level floor".takeUnless { style.dockAlpha in floor..1f },
                    "gloss, shade, shadow or glows with glass effects off".takeUnless { flat },
                    "accent panel alpha ${style.accentPanelAlpha} below the panel's".takeUnless { style.accentPanelAlpha in style.panelAlpha..1f },
                    "glows drawn over the ${label(scene)}".takeUnless { scene == GlassScene.GLOWS || style.glows.all { it.alpha == 0f } },
                    "shadow drawn over the ${label(scene)}".takeUnless { scene == GlassScene.GLOWS || style.shadowAlpha == 0f },
                    "backdrop plate over the glows".takeUnless { scene != GlassScene.GLOWS || style.backdropPlateAlpha == 0f },
                )
                if (problems.isEmpty()) null else "${v.name} over the ${label(scene)}, $level: ${problems.joinToString()}"
            }
        }
        assertTrue(failures.joinToString("\n"), failures.isEmpty())
    }

    /**
     * The dock's fill, plain and at its gloss's and shade's peaks, over everything that can scroll
     * under it; with Retrowave effects also through the neon halo at every strength.
     */
    private fun computeDockFills(v: Variant, style: GlassStyle, scene: GlassScene): List<DockFill> {
        val retrowave = scene == GlassScene.SUNSET || scene == GlassScene.CITY
        val under = if (retrowave) ANY_CONTENT.flatMap { c -> (0..4).map { composite(v.primary, c, NEON_HALO * it / 4) } }.distinct() else ANY_CONTENT
        val dockPaint = paint(style.dockAlpha)
        val glossPaint = paint(style.glossAlpha)
        val shadePaint = paint(style.shadeAlpha)
        return under.flatMap { content ->
            val fill = composite(v.container, content, dockPaint)
            listOf(
                DockFill(content, 0, fill),
                DockFill(content, 1, composite(WHITE, fill, glossPaint)),
                DockFill(content, 2, composite(BLACK, fill, shadePaint)),
            )
        }
    }

    /** Colors under a panel: the glows and a neighboring panel's shadow where it reaches, or a drawn scene, Retrowave's under the neon halo. */
    private fun computePanelBackdrops(v: Variant, style: GlassStyle, scene: GlassScene): List<Int> = when (scene) {
        GlassScene.GLOWS -> cachedGlowBackdrops(v, style.level).flatMap { listOf(it, composite(BLACK, it, style.shadowAlpha * SHADOW_REACH)) }.distinct()
        GlassScene.SUNSET, GlassScene.CITY -> withNeonHalo(v, cachedSceneColors(v, scene))
        else -> cachedSceneColors(v, scene)
    }

    private fun cachedStyle(v: Variant, scene: GlassScene, level: GlassEffects): GlassStyle =
        STYLES.computeIfAbsent(v.name) { java.util.concurrent.ConcurrentHashMap() }
            .computeIfAbsent(scene.ordinal * LEVELS + level.ordinal) { v.style(scene, level) }

    private fun cachedPanelBackdrops(v: Variant, scene: GlassScene, level: GlassEffects): List<Int> =
        PANEL_BACKDROPS.computeIfAbsent(v.name) { java.util.concurrent.ConcurrentHashMap() }
            .computeIfAbsent(scene.ordinal * LEVELS + level.ordinal) {
                computePanelBackdrops(v, cachedStyle(v, scene, level), scene)
            }

    private fun cachedGlowBackdrops(v: Variant, level: GlassEffects): List<Int> =
        GLOW_BACKDROPS.computeIfAbsent(v.name) { java.util.concurrent.ConcurrentHashMap() }
            .computeIfAbsent(level.ordinal) {
                glowBackdrops(v, cachedStyle(v, GlassScene.GLOWS, level))
            }

    private fun cachedDockFills(v: Variant, scene: GlassScene, level: GlassEffects): List<DockFill> =
        DOCK_FILLS.computeIfAbsent(v.name) { java.util.concurrent.ConcurrentHashMap() }
            .computeIfAbsent(scene.ordinal * LEVELS + level.ordinal) {
                computeDockFills(v, cachedStyle(v, scene, level), scene)
            }

    /** A drawn scene's colors, which text drawn straight on it sees through its plate. */
    private fun cachedSceneColors(v: Variant, scene: GlassScene): List<Int> =
        SCENE_COLORS.computeIfAbsent(v.name) { java.util.concurrent.ConcurrentHashMap() }
            .computeIfAbsent(scene) { sceneColors(v, scene) }

    private fun sceneColors(v: Variant, scene: GlassScene): List<Int> = when (scene) {
        GlassScene.GLOWS -> error("the glows are fitted, not drawn")
        GlassScene.AURORA -> auroraScene(v)
        GlassScene.MESH -> meshScene(v)
        GlassScene.SUNSET -> sunsetScene(v)
        GlassScene.CITY -> cityScene(v)
        GlassScene.WAVES -> waveScene(v, XmbBackdropScene.WAVES)
        GlassScene.DEEP -> deepScene(v)
    }

    /** The aurora's gradient, at every eighth of the way between its stops. */
    private fun auroraScene(v: Variant): List<Int> {
        val steps = (0..8).map { it / 8.0 }
        return AuroraColors(v.scheme, v.isDark).stops.map(::argb).zipWithNext().flatMap { (a, b) -> steps.map { lerp(a, b, it) } }.distinct()
    }

    /** The background, and the mesh's lines at every eighth of their strength, as antialiasing blends their edges into it. */
    private fun meshScene(v: Variant): List<Int> {
        val line = argb(meshLine(v.scheme, v.isDark))
        return (0..8).map { lerp(v.background, line, it / 8.0) }.distinct()
    }

    /**
     * The XMB waves' gradient, and across the band the ribbons reach, every point under none to all of
     * the ribbons, plain, under a crest's glow, and under its glow and line.
     */
    private fun waveScene(v: Variant, scene: XmbBackdropScene): List<Int> {
        val waves = WaveColors(v.scheme, v.isDark, scene)
        fun layer(color: Color, under: Int) = composite(argb(color), under, paint(color.alpha))
        val steps = (0..8).map { it / 8.0 }
        val sky = listOf(waves.top, waves.middle, waves.bottom).map(::argb).zipWithNext().flatMap { (a, b) -> steps.map { lerp(a, b, it) } }
        val band = WaveColors.BAND
        val underRibbons = (0..16).map { argb(waves.skyAt(band.start + (band.endInclusive - band.start) * it / 16f)) }
        val lit = underRibbons.flatMap { under ->
            (1..WaveColors.MAX_OVERLAP).runningFold(under) { color, _ -> layer(waves.ribbon, color) }.flatMap { ribbons ->
                val glow = layer(waves.crestGlow, ribbons)
                listOf(ribbons, glow, layer(waves.crest, glow))
            }
        }
        return (sky + lit).distinct()
    }

    /**
     * Deep: its gradient under its pool of light at every quarter of its strength; and across the band its
     * sheets reach, every point under the strands stacked to every eighth of [WaveColors.STRAND_STACK]
     * strands, and a sparkle, its halo under it, at every quarter of its brightness.
     */
    private fun deepScene(v: Variant): List<Int> {
        val waves = WaveColors(v.scheme, v.isDark, XmbBackdropScene.DEEP)
        fun layer(color: Color, alpha: Double, under: Int) = composite(argb(color), under, paint(alpha.toFloat()))
        val steps = (0..8).map { it / 8.0 }
        val quarters = (0..4).map { it / 4.0 }
        val sky = listOf(waves.top, waves.middle, waves.bottom).map(::argb).zipWithNext().flatMap { (a, b) -> steps.map { lerp(a, b, it) } }
        val band = WaveColors.DEEP_BAND
        val under = (0..16).map { argb(waves.skyAt(band.start + (band.endInclusive - band.start) * it / 16f)) }
        val pooled = (sky + under).flatMap { base -> quarters.map { layer(waves.pool, waves.pool.alpha * it, base) } }
        val strands = under.flatMap { base -> quarters.map { layer(waves.pool, waves.pool.alpha * it, base) } }.flatMap { base ->
            steps.map { layer(waves.strand, minOf(1.0, waves.strand.alpha * WaveColors.STRAND_STACK * it), base) }
        }
        val sparkles = strands.flatMap { base ->
            quarters.map { layer(waves.sparkle, waves.sparkle.alpha * it, layer(waves.sparkle, waves.sparkle.alpha * it * 0.25, base)) }
        }
        return (pooled + strands + sparkles).distinct()
    }

    /** The background under every combination of glows, each at every tenth of its strength, in drawing order. */
    private fun glowBackdrops(v: Variant, style: GlassStyle): List<Int> =
        style.glows.fold(listOf(v.background)) { layers, glow ->
            layers.flatMap { under -> (0..10).map { composite(glow.color.toArgb(), under, glow.alpha * it / 10.0) } }.distinct()
        }

    /** Retrowave's [colors], each also under a card's neon halo at every strength. */
    private fun withNeonHalo(v: Variant, colors: List<Int>): List<Int> {
        val steps = (0..4).map { it / 4.0 }
        return colors.flatMap { under -> steps.map { composite(v.primary, under, NEON_HALO * it) } }.distinct()
    }

    /** The Retrowave sunset across its gradients: the sky, the sun and its glow, the floor, grid, horizon and stars. */
    private fun sunsetScene(v: Variant): List<Int> {
        val sunset = SunsetColors(v.scheme, v.isDark)
        val steps = (0..4).map { it / 4.0 }
        val glowAtSun = (0..6).map { composite(argb(sunset.sunGlow), argb(sunset.skyBottom), sunset.sunGlow.alpha * it / 6.0) }
        val sun = steps.flatMap { t ->
            val color = lerp(argb(sunset.sunTop), argb(sunset.sunBottom), t)
            glowAtSun.map { composite(color, it, sunset.sunAlpha.toDouble()) }
        }
        return (sunsetSky(sunset) + glowAtSun + sun + sunsetGround(sunset)).distinct()
    }

    /**
     * Night city as it's drawn: every color of the picture at a landscape and a portrait size, cut down to
     * the brightest and darkest 64 and every 50th of the rest (a panel's or a plate's luminance follows
     * what's under it, so the extremes are the hardest).
     */
    private fun cityScene(v: Variant): List<Int> = CITY_COLORS.computeIfAbsent(v.name) {
        val colors = CityColors(v.scheme, v.isDark)
        val sorted = listOf(640 to 360, 360 to 640).flatMap { (w, h) -> NightCity.render(w, h, colors).asIterable() }.distinct().sortedBy(::luminance)
        (sorted.take(64) + sorted.takeLast(64) + sorted.filterIndexed { i, _ -> i % 50 == 0 }).distinct()
    }

    /** The sunset's sky across its gradient, and its stars in dark themes. */
    private fun sunsetSky(sunset: SunsetColors): List<Int> {
        val steps = (0..4).map { it / 4.0 }
        val sky = listOf(sunset.skyTop, sunset.skyMiddle, sunset.skyBottom).map(::argb).zipWithNext().flatMap { (a, b) -> steps.map { lerp(a, b, it) } }
        val stars = if (sunset.isDark) steps.map { composite(argb(sunset.star), argb(sunset.skyTop), 0.15 + (sunset.starMaxAlpha - 0.15) * it) } else emptyList()
        return sky + stars
    }

    /** The sunset's floor across its gradient, its grid at every strength, and the horizon's glow and line. */
    private fun sunsetGround(sunset: SunsetColors): List<Int> {
        val steps = (0..4).map { it / 4.0 }
        val floor = steps.map { lerp(argb(sunset.floorTop), argb(sunset.floorBottom), it) }
        val grid = floor.flatMap { under -> steps.map { composite(argb(sunset.grid), under, sunset.grid.alpha * it) } }
        val horizon = listOf(argb(sunset.skyBottom), argb(sunset.floorTop)).flatMap { under ->
            steps.map { composite(argb(sunset.horizonGlow), under, sunset.horizonGlow.alpha * it) } +
                composite(argb(sunset.horizonLine), under, sunset.horizonLine.alpha.toDouble())
        }
        return floor + grid + horizon
    }

    /** [color] made opaque, for layering at its own alpha. */
    private fun argb(color: Color) = color.copy(alpha = 1f).toArgb()

    private fun assertAll(checks: (Variant, GlassScene, GlassEffects, MutableList<String>) -> Unit) {
        val failures = variants.parallelStream().map { v ->
            val out = ArrayList<String>()
            for (scene in GlassScene.entries) {
                for (level in GlassEffects.entries) {
                    checks(v, scene, level, out)
                }
            }
            out
        }.collect(java.util.stream.Collectors.toList()).flatMap { it }
        assertTrue("${failures.size} failures\n" + failures.take(25).joinToString("\n"), failures.isEmpty())
    }

    private companion object {
        val WHITE = 0xFFFFFFFF.toInt()
        val BLACK = 0xFF000000.toInt()

        /**
         * Share of a panel's shadow that reaches text or a neighboring panel, as the app assumes: the
         * shadow is offset 4 dp with a 12 dp blur, and both sit at least 8 dp from a panel's edges.
         */
        const val SHADOW_REACH = 0.1

        /** Peak alpha of a card's neon halo at the cards' intensity. */
        const val NEON_HALO = 0.55 * 0.45

        const val DARK_GLOW_LUMINANCE = 0.03
        const val LUMINANCE_ROUNDING = 0.005

        val LEVELS = GlassEffects.entries.size

        val BODY_ROLES = arrayOf("onSurface", "onSurfaceVariant", "primary")
        val ACCENT_ROLES = arrayOf(
            "onSurface", "onSurfaceVariant", "primary", "secondary", "tertiary", "error", "success", "warning",
        )
        val SCREEN_ROLES = arrayOf("onBackground", "onSurfaceVariant", "primary")

        /** sRGB 8-bit channel to linear, computed once instead of calling pow on every contrast sample. */
        val SRGB_TO_LINEAR = DoubleArray(256) { value ->
            val c = value / 255.0
            if (c <= 0.03928) c / 12.92 else ((c + 0.055) / 1.055).pow(2.4)
        }

        val LUMINANCES = ThreadLocal.withInitial { LuminanceTable(SRGB_TO_LINEAR) }

        // Results shared across JUnit's per-test class instances so each theme/scene/level is built once.
        val STYLES = java.util.concurrent.ConcurrentHashMap<String, java.util.concurrent.ConcurrentHashMap<Int, GlassStyle>>()
        val PANEL_BACKDROPS = java.util.concurrent.ConcurrentHashMap<String, java.util.concurrent.ConcurrentHashMap<Int, List<Int>>>()
        val GLOW_BACKDROPS = java.util.concurrent.ConcurrentHashMap<String, java.util.concurrent.ConcurrentHashMap<Int, List<Int>>>()
        val DOCK_FILLS = java.util.concurrent.ConcurrentHashMap<String, java.util.concurrent.ConcurrentHashMap<Int, List<DockFill>>>()
        val SCENE_COLORS = java.util.concurrent.ConcurrentHashMap<String, java.util.concurrent.ConcurrentHashMap<GlassScene, List<Int>>>()
        val CITY_COLORS = java.util.concurrent.ConcurrentHashMap<String, List<Int>>()

        val ANY_CONTENT: List<Int> = run {
            val greys = (0..255 step 5).map { (0xFF shl 24) or (it shl 16) or (it shl 8) or it }
            val hues = listOf(0xFF0000, 0x00FF00, 0x0000FF, 0x00FFFF, 0xFF00FF, 0xFFFF00).map { it or (0xFF shl 24) }
            val strengths = (1..4).map { it / 4.0 }
            (greys + hues.flatMap { hue -> strengths.flatMap { t -> listOf(composite(hue, BLACK, t), composite(hue, WHITE, t)) } }).distinct()
        }

        /** [foreground] at [alpha] over opaque [background], blended per 8-bit channel as the screen does. */
        fun composite(foreground: Int, background: Int, alpha: Double): Int {
            fun channel(shift: Int) = ((foreground shr shift and 0xFF) * alpha + (background shr shift and 0xFF) * (1 - alpha)).roundToInt()
            return (0xFF shl 24) or (channel(16) shl 16) or (channel(8) shl 8) or channel(0)
        }

        fun composite(foreground: Int, background: Int, alpha: Float) = composite(foreground, background, alpha.toDouble())

        /** A style alpha as the screen applies it: Compose passes paint alpha to Android as 8 bits, rounded. */
        fun paint(alpha: Float): Double = (alpha * 255f).roundToInt() / 255.0

        /** Gradient interpolation between two opaque colors, per 8-bit channel. */
        fun lerp(a: Int, b: Int, t: Double) = composite(b, a, t)

        fun contrast(a: Int, b: Int): Double {
            val la = luminance(a)
            val lb = luminance(b)
            return (max(la, lb) + 0.05) / (min(la, lb) + 0.05)
        }

        /** WCAG 2 relative luminance of an sRGB color, through the precomputed channel table. */
        fun luminance(argb: Int): Double = LUMINANCES.get()!!.get(argb)

        fun label(scene: GlassScene) = scene.name.lowercase(Locale.ROOT)

        fun hex(argb: Int) = String.format(Locale.ROOT, "#%06x", argb and 0xFFFFFF)

        fun fmt(x: Double) = String.format(Locale.ROOT, "%.2f", x)
    }

    /** Primitive int -> double cache, avoiding boxing on every luminance lookup. */
    private class LuminanceTable(private val table: DoubleArray) {
        private var keys = IntArray(4096)
        private var values = DoubleArray(4096) { Double.NaN }
        private var size = 0

        fun get(argb: Int): Double {
            val mask = keys.size - 1
            var i = spread(argb) and mask
            while (true) {
                val value = values[i]
                if (value.isNaN()) {
                    val computed = 0.2126 * table[argb shr 16 and 0xFF] +
                        0.7152 * table[argb shr 8 and 0xFF] +
                        0.0722 * table[argb and 0xFF]
                    if ((size + 1) * 2 >= keys.size) {
                        grow()
                        insert(argb, computed)
                    } else {
                        keys[i] = argb
                        values[i] = computed
                        size++
                    }
                    return computed
                }
                if (keys[i] == argb) return value
                i = (i + 1) and mask
            }
        }

        private fun insert(key: Int, value: Double) {
            val mask = keys.size - 1
            var i = spread(key) and mask
            while (!values[i].isNaN()) i = (i + 1) and mask
            keys[i] = key
            values[i] = value
            size++
        }

        private fun grow() {
            val oldKeys = keys
            val oldValues = values
            keys = IntArray(oldKeys.size * 2)
            values = DoubleArray(oldValues.size * 2) { Double.NaN }
            size = 0
            for (i in oldValues.indices) {
                if (!oldValues[i].isNaN()) insert(oldKeys[i], oldValues[i])
            }
        }

        private fun spread(x: Int): Int {
            val h = x * 0x9E3779B9.toInt()
            return h xor (h ushr 16)
        }
    }
}
