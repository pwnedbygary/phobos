package com.phobos.emulator.ui.carts

import android.view.TextureView
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.viewinterop.AndroidView
import com.phobos.emulator.data.GameKey
import com.phobos.emulator.data.GameTitleDisplay
import com.phobos.emulator.ui.RomFile
import java.io.File

/**
 * The one live cart/disc: the focused game's shell on its own surface, rotatable by right stick or touch drag.
 * Only exists while no game is loaded — the engine is released before a game starts and created again after.
 */
@Composable
fun LiveCartView(
    system: String,
    rom: RomFile?,
    labels: Map<GameKey, File>,
    boxes: Map<GameKey, File>,
    themeKey: String,
    looks: Map<GameKey, LookResolver.Look>,
    specialEditions: Boolean,
    wearOn: Boolean,
    engraving: String,
    playtimeSeconds: (RomFile) -> Long,
    title: String? = null,
    titleMode: GameTitleDisplay = GameTitleDisplay.ENGLISH,
    asBox: Boolean = false,
    zoom: Float = 1f,
    studio: Boolean = true,
    autoSpin: Boolean = true,
    gentleSway: Boolean = false,
    baseYawDeg: Float = 0f,
    basePitchDeg: Float = 16.7f,
    clearColor: Color? = null,
    onTap: (() -> Unit)? = null,
    modifier: Modifier = Modifier,
) {
    val context = LocalContext.current
    val shape = if (asBox) CartShapes.boxShape(system) else (CartShapes.cartShape(system) ?: return)
    val disc = !asBox && CartShapes.isDisc(system)
    val renderShape = if (!asBox && CartShapes.entry(system)?.id == "gba" && engraving != "none") "gba-$engraving" else shape
    val key = rom?.let { GameKey(system, it.name) }
    val look = if (asBox) null else (key?.let { looks[it] } ?: rom?.let { if (specialEditions) LookResolver.findSpecialEdition(it.name, system) else null })
    val wear = if (!asBox && wearOn && rom != null) LookResolver.wearLevel(playtimeSeconds(rom), "on") else 0
    val label = key?.let { labels[it] }
    val box = key?.let { boxes[it] }
    val shownTitle = title ?: rom?.let { com.phobos.emulator.util.gameTitle(it.name, it.title, titleMode) } ?: ""
    val clearRgb = remember(clearColor) { clearColor?.let { floatArrayOf(it.red, it.green, it.blue) } }

    var renderer by remember { mutableStateOf<CartRenderer?>(null) }
    var surfaceReady by remember { mutableIntStateOf(0) }
    DisposableEffect(Unit) {
        CartStick.attach()
        onDispose {
            CartStick.detach()
            renderer?.detach()
            renderer = null
        }
    }
    Box(
        modifier = modifier
            .pointerInput(onTap) {
                if (onTap != null) {
                    detectTapGestures(onTap = { onTap() })
                }
            }
            .pointerInput(Unit) {
                detectDragGestures { change, dragAmount ->
                    change.consume()
                    CartStick.addDrag(dragAmount.x * 0.008, dragAmount.y * 0.006)
                }
            },
    ) {
        AndroidView(
            factory = { ctx ->
                TextureView(ctx).apply { isOpaque = studio }.also { texture ->
                    renderer = CartRenderer(
                        context = ctx,
                        textureView = texture,
                        zoom = zoom,
                        studio = studio,
                        autoSpin = autoSpin,
                        gentleSway = gentleSway,
                        clearColorRgb = clearRgb,
                        onSurfaceReady = { surfaceReady++ },
                    ).also { it.attach() }
                }
            },
            modifier = Modifier.matchParentSize(),
        )
    }
    LaunchedEffect(clearRgb, renderer) {
        clearRgb?.let { renderer?.setClearColor(it[0], it[1], it[2]) }
    }
    LaunchedEffect(
        renderShape, disc, asBox, look, wear, label?.lastModified(), label?.length(),
        box?.lastModified(), box?.length(), shownTitle, themeKey, baseYawDeg, basePitchDeg, renderer, surfaceReady,
    ) {
        val r = renderer ?: return@LaunchedEffect
        val bitmap = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
            if (asBox) {
                CartLabelSource.boxCover(context, shownTitle, box, themeKey)
            } else {
                CartLabelSource.label(context, system, shownTitle, box, label, themeKey)
            }
        }
        r.show(
            shape = renderShape,
            disc = disc,
            asBox = asBox,
            look = look,
            wear = wear,
            label = bitmap,
            baseYawDeg = baseYawDeg,
            basePitchDeg = basePitchDeg,
        )
        bitmap?.recycle()
    }
}
