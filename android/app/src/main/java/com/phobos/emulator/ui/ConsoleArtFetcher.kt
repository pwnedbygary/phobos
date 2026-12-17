package com.phobos.emulator.ui

import android.content.Context
import android.graphics.Bitmap
import coil.ImageLoader
import coil.decode.DataSource
import coil.decode.ImageSource
import coil.fetch.FetchResult
import coil.fetch.Fetcher
import coil.fetch.SourceResult
import coil.key.Keyer
import coil.request.ImageRequest
import coil.request.Options
import coil.size.Size
import coil.transform.Transformation
import com.phobos.emulator.ui.theme.ConsoleArtPalette
import com.phobos.emulator.ui.theme.ConsoleColors
import com.phobos.emulator.ui.theme.ConsoleFinish
import com.phobos.emulator.ui.theme.ConsoleTreatment
import com.phobos.emulator.ui.theme.withoutHalo
import okio.Buffer

/**
 * A console illustration from `assets/platforms`: drawn in its original untinted SVG colors for
 * [ConsoleTreatment.SYSTEMATIC], or, for a treatment drawn from the SVG, in its own greys without its halo,
 * for [ConsoleFinishing] to finish.
 */
data class ConsoleArt(val asset: String, val palette: ConsoleArtPalette, val treatment: ConsoleTreatment)

/** Caches each illustration once per theme and treatment (or once per asset for Systematic). */
internal fun consoleArtCacheKey(data: ConsoleArt): String =
    if (data.treatment == ConsoleTreatment.SYSTEMATIC) "${data.asset}:${data.treatment}"
    else "${data.asset}:${data.palette.key}:${data.treatment}"

/** Caches each illustration once per theme and treatment (or once per asset for Systematic). */
class ConsoleArtKeyer : Keyer<ConsoleArt> {
    override fun key(data: ConsoleArt, options: Options) = consoleArtCacheKey(data)
}

/** Returns the SVG text for [treatment]: original untinted SVG for Systematic, halo-stripped for finished styles. */
internal fun consoleArtSvg(svg: String, treatment: ConsoleTreatment): String =
    if (treatment == ConsoleTreatment.SYSTEMATIC) svg else withoutHalo(svg)

/** Reads the illustration's SVG and leaves it untinted for Systematic, or takes its halo off for Coil's SvgDecoder. */
class ConsoleArtFetcher(private val art: ConsoleArt, private val options: Options) : Fetcher {
    override suspend fun fetch(): FetchResult {
        val svg = options.context.assets.open("platforms/${art.asset}.svg").use { it.readBytes().decodeToString() }
        val text = consoleArtSvg(svg, art.treatment)
        return SourceResult(
            source = ImageSource(Buffer().writeUtf8(text), options.context),
            mimeType = "image/svg+xml",
            dataSource = DataSource.DISK,
        )
    }

    class Factory : Fetcher.Factory<ConsoleArt> {
        override fun create(data: ConsoleArt, options: Options, imageLoader: ImageLoader): Fetcher = ConsoleArtFetcher(data, options)
    }
}

/** Finishes an illustration drawn without its halo in [treatment] ([ConsoleFinish]), in [colors]. */
class ConsoleFinishing(private val treatment: ConsoleTreatment, private val colors: ConsoleColors) : Transformation {
    override val cacheKey: String = "finish:$treatment:${colors.key}"

    override fun equals(other: Any?) = other is ConsoleFinishing && other.cacheKey == cacheKey

    override fun hashCode() = cacheKey.hashCode()

    override suspend fun transform(input: Bitmap, size: Size): Bitmap {
        val pixels = IntArray(input.width * input.height)
        input.getPixels(pixels, 0, input.width, 0, 0, input.width, input.height)
        val finished = ConsoleFinish.apply(treatment, pixels, input.width, input.height, colors)
        return Bitmap.createBitmap(finished.pixels, finished.width, finished.height, Bitmap.Config.ARGB_8888)
    }
}

/** Pixelated treatments draw via [PixelConsole]; Coil's SVG pipeline falls back to Systematic if ever passed one. */
internal fun resolvedConsoleArtTreatment(treatment: ConsoleTreatment): ConsoleTreatment =
    if (treatment.pixelated) ConsoleTreatment.SYSTEMATIC else treatment

/** The request for [asset]'s console in [art]'s treatment and colors, shown in a [box] pixels square. */
fun consoleArtRequest(context: Context, asset: String, art: LibraryArt, box: Int): ImageRequest {
    val treatment = resolvedConsoleArtTreatment(art.treatment)
    return ImageRequest.Builder(context)
        .data(ConsoleArt(asset, art.palette, treatment))
        .apply {
            if (treatment != ConsoleTreatment.SYSTEMATIC) {
                size(ConsoleFinish.inside(box))
                transformations(ConsoleFinishing(treatment, art.colors))
            }
        }
        .build()
}
