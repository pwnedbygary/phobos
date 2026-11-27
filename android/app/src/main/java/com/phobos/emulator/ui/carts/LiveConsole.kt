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
import androidx.compose.ui.viewinterop.AndroidView

/**
 * Live 3D console/handheld showcase for Cartouche's home stage: renders the platform's standalone GLB
 * via Filament with right-stick and touch-drag orbit.
 */
@Composable
fun LiveConsoleView(
    spec: ConsoleSpec,
    clearColor: Color,
    modifier: Modifier = Modifier,
    onTap: (() -> Unit)? = null,
) {
    val modelId = spec.modelId ?: return
    val clearRgb = remember(clearColor) { floatArrayOf(clearColor.red, clearColor.green, clearColor.blue) }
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
                TextureView(ctx).apply { isOpaque = false }.also { texture ->
                    renderer = CartRenderer(
                        context = ctx,
                        textureView = texture,
                        zoom = 0.82f,
                        studio = false,
                        autoSpin = false,
                        gentleSway = true,
                        clearColorRgb = clearRgb,
                        onSurfaceReady = { surfaceReady++ },
                    ).also { it.attach() }
                }
            },
            modifier = Modifier.matchParentSize(),
        )
    }

    LaunchedEffect(clearRgb, renderer) {
        renderer?.setClearColor(clearRgb[0], clearRgb[1], clearRgb[2])
    }

    LaunchedEffect(modelId, spec.yawDeg, spec.pitchDeg, spec.zoom, renderer, surfaceReady) {
        renderer?.showConsole(
            modelId = modelId,
            baseYawDeg = spec.yawDeg,
            basePitchDeg = spec.pitchDeg,
            modelZoom = spec.zoom,
        )
    }
}
