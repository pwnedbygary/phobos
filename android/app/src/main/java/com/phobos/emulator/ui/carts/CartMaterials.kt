package com.phobos.emulator.ui.carts

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import com.google.android.filament.Engine
import com.google.android.filament.MaterialInstance
import com.google.android.filament.Texture
import com.google.android.filament.TextureSampler
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * The per-game look on a loaded shell: the shell's colour and finish (with play-time wear as extra roughness), and
 * the game's label picture on the label primitive. The baked GLBs name their materials per part - `shell`, `dark`,
 * `metal`, `screws`, `pcb`, `glass`, `window`, `label` for carts and `disc`, `hub`, `stack`, `label` for discs - so
 * the parts are found by material name, in the live focused view and on the offscreen cards alike.
 */
object CartMaterials {

    /**
     * Roughness for [finish] adjusted by [wear] (0..3) relative to the finish's base roughness,
     * so `clear < translucent < glitter < metallic < solid` holds even when wear is enabled.
     */
    internal fun finishRoughness(finish: String, wear: Int): Float {
        val base = when (finish) {
            "clear" -> 0.08f
            "translucent" -> 0.16f
            "glitter" -> 0.24f
            "metallic" -> 0.30f
            "glow" -> 0.55f
            else -> 0.50f
        }
        return (base + 0.06f * wear.coerceAtLeast(0)).coerceAtMost(0.95f)
    }

    /**
     * Luminous emissive RGB for `"glow"` derived from [hexColor]. Dark or neutral shell colours lift
     * toward a classic phosphor green-white glow so they unmistakably emit light.
     */
    internal fun glowEmissive(hexColor: String): FloatArray {
        val rgb = parse(hexColor)
        val maxC = maxOf(rgb[0], rgb[1], rgb[2])
        if (maxC < 0.25f) {
            return floatArrayOf(0.32f, 0.78f, 0.38f)
        }
        return floatArrayOf(
            (rgb[0] * 0.75f + 0.12f).coerceIn(0f, 1f),
            (rgb[1] * 0.75f + 0.18f).coerceIn(0f, 1f),
            (rgb[2] * 0.75f + 0.12f).coerceIn(0f, 1f),
        )
    }

    /** Applies [look] and [wear] to the shell parts of [entities]; the label bitmap, when given, to `label`. */
    fun apply(
        engine: Engine,
        entities: IntArray,
        look: LookResolver.Look?,
        wear: Int,
        label: Bitmap?,
        defaultShell: String? = null,
        shape: String? = null,
        context: Context? = null,
    ): List<Texture> {
        val created = mutableListOf<Texture>()
        val rm = engine.renderableManager
        // One texture per call, shared by every label primitive of the same shell.
        var labelTexture: Texture? = null
        val isPsxDisc = shape == "psx"
        for (e in entities) {
            if (!rm.hasComponent(e)) continue
            val instance = rm.getInstance(e)
            for (primitive in 0 until rm.getPrimitiveCount(instance)) {
                val mi = rm.getMaterialInstanceAt(instance, primitive)
                // Filament's Java getMaterialInstanceAt() wraps the native instance without a Material reference, so
                // getMaterial() is null for gltfio assets; the instance's name is the glTF material's (shell, label).
                when (mi.name) {
                    "shell" -> {
                        val finish = look?.finish ?: "solid"
                        val shellHex = resolvedShellHex(look, defaultShell)
                        applyColour(mi, finish, shellHex)
                        applyFinish(mi, finish, shellHex, wear, engine, context)
                    }
                    "disc" -> {
                        if (isPsxDisc) {
                            mi.setParameter("baseColorFactor", 0.045f, 0.045f, 0.06f, 1.0f)
                            mi.setParameter("metallicFactor", 0.72f)
                            mi.setParameter("roughnessFactor", 0.14f)
                        } else {
                            mi.setParameter("baseColorFactor", 0.82f, 0.85f, 0.90f, 1.0f)
                            mi.setParameter("metallicFactor", 0.90f)
                            mi.setParameter("roughnessFactor", 0.16f)
                        }
                    }
                    "hub" -> {
                        if (isPsxDisc || shape == "minidisc") {
                            mi.setParameter("baseColorFactor", 0.14f, 0.14f, 0.16f, 1.0f)
                        } else {
                            mi.setParameter("baseColorFactor", 0.72f, 0.74f, 0.78f, 1.0f)
                        }
                        mi.setParameter("metallicFactor", 0.20f)
                        mi.setParameter("roughnessFactor", 0.18f)
                    }
                    "stack" -> {
                        mi.setParameter("metallicFactor", 0.45f)
                        mi.setParameter("roughnessFactor", 0.25f)
                    }
                    "label" -> {
                        // Never leave the material without a map: a label texture is destroyed after the draw by the
                        // caller, and a later draw with no label must not sample freed memory.
                        val texture = label?.let { bmp ->
                            labelTexture ?: texture(engine, bmp).also {
                                labelTexture = it
                                created += it
                            }
                        } ?: placeholder(engine)
                        mi.setParameter("baseColorMap", texture, sampler())
                    }
                }
            }
        }
        return created
    }

    /** Rebinds every `label` primitive on [entities] to [placeholder] so callers can safely destroy label bitmaps after flushing. */
    fun resetLabels(engine: Engine, entities: IntArray) {
        val rm = engine.renderableManager
        val fallback = placeholder(engine)
        for (e in entities) {
            if (!rm.hasComponent(e)) continue
            val instance = rm.getInstance(e)
            for (primitive in 0 until rm.getPrimitiveCount(instance)) {
                val mi = rm.getMaterialInstanceAt(instance, primitive)
                if (mi.name == "label") {
                    mi.setParameter("baseColorMap", fallback, sampler())
                }
            }
        }
    }

    /**
     * Cached per-engine textures (1x1 white label placeholder, 1x1 flat normal, and glitter normal map),
     * destroyed explicitly via [release] when [CartsEngine] tears down.
     */
    private val placeholders = java.util.WeakHashMap<Engine, Texture>()
    private val glitterNormals = java.util.WeakHashMap<Engine, Texture>()
    private val flatNormals = java.util.WeakHashMap<Engine, Texture>()

    /** Destroys any per-engine cached textures for [engine]; call after assets/materials are torn down and before `engine.destroy()`. */
    @Synchronized
    fun release(engine: Engine) {
        placeholders.remove(engine)?.let { runCatching { engine.destroyTexture(it) } }
        glitterNormals.remove(engine)?.let { runCatching { engine.destroyTexture(it) } }
        flatNormals.remove(engine)?.let { runCatching { engine.destroyTexture(it) } }
    }

    @Synchronized
    private fun placeholder(engine: Engine): Texture {
        placeholders[engine]?.let { return it }
        val t = Texture.Builder()
            .width(1)
            .height(1)
            .levels(1)
            .sampler(Texture.Sampler.SAMPLER_2D)
            .format(Texture.InternalFormat.RGBA8)
            .usage(Texture.Usage.SAMPLEABLE or Texture.Usage.UPLOADABLE)
            .build(engine)
        val buffer = ByteBuffer.allocateDirect(4).order(ByteOrder.nativeOrder())
        buffer.put(0, 255.toByte())
        buffer.put(1, 255.toByte())
        buffer.put(2, 255.toByte())
        buffer.put(3, 255.toByte())
        t.setImage(engine, 0, 0, 0, 1, 1, Texture.PixelBufferDescriptor(buffer, Texture.Format.RGBA, Texture.Type.UBYTE))
        placeholders[engine] = t
        return t
    }

    @Synchronized
    private fun flatNormal(engine: Engine): Texture {
        flatNormals[engine]?.let { return it }
        val t = Texture.Builder()
            .width(1)
            .height(1)
            .levels(1)
            .sampler(Texture.Sampler.SAMPLER_2D)
            .format(Texture.InternalFormat.RGBA8)
            .usage(Texture.Usage.SAMPLEABLE or Texture.Usage.UPLOADABLE)
            .build(engine)
        val buffer = ByteBuffer.allocateDirect(4).order(ByteOrder.nativeOrder())
        buffer.put(0, 128.toByte())
        buffer.put(1, 128.toByte())
        buffer.put(2, 255.toByte())
        buffer.put(3, 255.toByte())
        t.setImage(engine, 0, 0, 0, 1, 1, Texture.PixelBufferDescriptor(buffer, Texture.Format.RGBA, Texture.Type.UBYTE))
        flatNormals[engine] = t
        return t
    }

    @Synchronized
    private fun glitterNormal(engine: Engine, context: Context?): Texture {
        glitterNormals[engine]?.let { return it }
        val bmp = context?.let { ctx ->
            runCatching {
                ctx.assets.open("carts/textures/glitter-normal.png").use { BitmapFactory.decodeStream(it) }
            }.getOrNull()
        } ?: return flatNormal(engine)
        return try {
            val t = Texture.Builder()
                .width(bmp.width)
                .height(bmp.height)
                .levels(1)
                .sampler(Texture.Sampler.SAMPLER_2D)
                .format(Texture.InternalFormat.RGBA8)
                .usage(Texture.Usage.SAMPLEABLE or Texture.Usage.UPLOADABLE)
                .build(engine)
            val buffer = ByteBuffer.allocateDirect(bmp.width * bmp.height * 4).order(ByteOrder.nativeOrder())
            val row = IntArray(bmp.width)
            for (y in 0 until bmp.height) {
                bmp.getPixels(row, 0, bmp.width, 0, y, bmp.width, 1)
                for (x in row.indices) {
                    val p = row[x]
                    buffer.put(((p ushr 16) and 0xFF).toByte())
                    buffer.put(((p ushr 8) and 0xFF).toByte())
                    buffer.put((p and 0xFF).toByte())
                    buffer.put(((p ushr 24) and 0xFF).toByte())
                }
            }
            buffer.rewind()
            t.setImage(engine, 0, Texture.PixelBufferDescriptor(buffer, Texture.Format.RGBA, Texture.Type.UBYTE))
            glitterNormals[engine] = t
            t
        } finally {
            bmp.recycle()
        }
    }

    private fun sampler() = TextureSampler().apply {
        minFilter = TextureSampler.MinFilter.LINEAR
        magFilter = TextureSampler.MagFilter.LINEAR
        wrapModeS = TextureSampler.WrapMode.CLAMP_TO_EDGE
        wrapModeT = TextureSampler.WrapMode.CLAMP_TO_EDGE
    }

    private fun repeatSampler() = TextureSampler().apply {
        minFilter = TextureSampler.MinFilter.LINEAR
        magFilter = TextureSampler.MagFilter.LINEAR
        wrapModeS = TextureSampler.WrapMode.REPEAT
        wrapModeT = TextureSampler.WrapMode.REPEAT
    }

    private fun parse(hex: String): FloatArray {
        val clean = hex.removePrefix("#")
        val v = clean.toIntOrNull(16) ?: 0x6F4FB0
        return floatArrayOf(
            ((v shr 16) and 0xFF) / 255f,
            ((v shr 8) and 0xFF) / 255f,
            (v and 0xFF) / 255f,
        )
    }

    private fun resolvedShellHex(look: LookResolver.Look?, defaultShell: String?): String =
        look?.color ?: defaultShell ?: LookResolver.defaultShellColors.getValue(look?.finish ?: "solid")

    private fun applyColour(mi: MaterialInstance, finish: String, shellHex: String) {
        val c = parse(shellHex)
        val alpha = when (finish) {
            "clear" -> 0.24f
            "translucent" -> 0.48f
            else -> 1f
        }
        val r = if (finish == "clear") (c[0] * 0.65f + 0.35f).coerceAtMost(1f) else c[0]
        val g = if (finish == "clear") (c[1] * 0.65f + 0.35f).coerceAtMost(1f) else c[1]
        val b = if (finish == "clear") (c[2] * 0.65f + 0.35f).coerceAtMost(1f) else c[2]
        // The four-float overload: setParameter(String, float[]) is Filament's mat4f one (it asserts 16 values).
        mi.setParameter("baseColorFactor", r, g, b, alpha)
    }

    private fun applyFinish(
        mi: MaterialInstance,
        finish: String,
        shellHex: String,
        wear: Int,
        engine: Engine,
        context: Context?,
    ) {
        when (finish) {
            "metallic" -> {
                mi.setParameter("metallicFactor", 0.95f)
                runCatching { mi.setParameter("emissiveFactor", 0f, 0f, 0f) }
            }
            "translucent", "clear" -> {
                mi.setParameter("metallicFactor", 0.05f)
                runCatching { mi.setParameter("emissiveFactor", 0f, 0f, 0f) }
            }
            "glitter" -> {
                mi.setParameter("metallicFactor", 0.65f)
                runCatching { mi.setParameter("emissiveFactor", 0f, 0f, 0f) }
                runCatching {
                    mi.setParameter("normalMap", glitterNormal(engine, context), repeatSampler())
                    mi.setParameter("normalScale", 1.8f)
                }
            }
            "glow" -> {
                mi.setParameter("metallicFactor", 0.0f)
                val e = glowEmissive(shellHex)
                runCatching { mi.setParameter("emissiveFactor", e[0], e[1], e[2]) }
            }
            else -> {
                mi.setParameter("metallicFactor", 0.0f)
                runCatching { mi.setParameter("emissiveFactor", 0f, 0f, 0f) }
            }
        }
        mi.setParameter("roughnessFactor", finishRoughness(finish, wear))
    }

    private fun texture(engine: Engine, bitmap: Bitmap): Texture {
        val texture = Texture.Builder()
            .width(bitmap.width)
            .height(bitmap.height)
            .levels(1)
            .sampler(Texture.Sampler.SAMPLER_2D)
            .format(Texture.InternalFormat.SRGB8_A8)
            .usage(Texture.Usage.SAMPLEABLE or Texture.Usage.UPLOADABLE)
            .build(engine)
        val buffer = ByteBuffer.allocateDirect(bitmap.width * bitmap.height * 4).order(ByteOrder.nativeOrder())
        val row = IntArray(bitmap.width)
        // The baked label primitive's v runs the other way from an Android bitmap's rows: without this flip the
        // title is printed upside down on the cart. The real scans and the generated label both need it.
        for (y in 0 until bitmap.height) {
            bitmap.getPixels(row, 0, bitmap.width, 0, bitmap.height - 1 - y, bitmap.width, 1)
            for (x in row.indices) {
                val p = row[x]
                buffer.put(((p ushr 16) and 0xFF).toByte())
                buffer.put(((p ushr 8) and 0xFF).toByte())
                buffer.put((p and 0xFF).toByte())
                buffer.put(((p ushr 24) and 0xFF).toByte())
            }
        }
        buffer.rewind()
        texture.setImage(engine, 0, Texture.PixelBufferDescriptor(
            buffer,
            Texture.Format.RGBA,
            Texture.Type.UBYTE,
        ))
        return texture
    }
}
