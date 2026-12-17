package com.phobos.emulator.ui.carts

import org.json.JSONArray
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.charset.StandardCharsets
import java.util.Base64

/**
 * gltfio's ubershader only exposes `baseColorMap` when the glTF material declares a base-color texture, and only
 * exposes `alphaMode = BLEND`, `normalMap`, and `emissiveFactor` when the glTF material declares those properties.
 * This patches a GLB in memory for `label` (unlit baseColorTexture) and `shell` (OPAQUE / BLEND / GLITTER +
 * emissiveFactor), while ensuring every `shell` primitive in GLITTER mode has `TEXCOORD_0`.
 */
internal object CartGlbLabelPatch {

    enum class ShellMode {
        OPAQUE,
        BLEND,
        GLITTER,
    }

    fun shellModeFor(finish: String?): ShellMode = when (finish) {
        "translucent", "clear" -> ShellMode.BLEND
        "glitter" -> ShellMode.GLITTER
        else -> ShellMode.OPAQUE
    }

    private const val MAGIC = 0x46546C67 // "glTF"
    private const val CHUNK_JSON = 0x4E4F534A
    private const val CHUNK_BIN = 0x004E4942

    /** 1x1 opaque white RGBA PNG, generated with no ancillary chunks (70 bytes). */
    private val WHITE_PNG: ByteArray = Base64.getDecoder().decode(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP4////fwAJ+wP99djxmgAAAABJRU5ErkJggg==",
    )

    /** 1x1 flat tangent-space normal (#8080FF) RGBA PNG (70 bytes). */
    private val FLAT_NORMAL_PNG: ByteArray = Base64.getDecoder().decode(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNoaPj/HwAGggL/s75RMwAAAABJRU5ErkJggg==",
    )

    private class BinAppender(initial: ByteArray) {
        private val out = ByteArrayOutputStream(initial.size + 256).apply { write(initial) }

        fun append(bytes: ByteArray): Pair<Int, Int> {
            val cur = out.size()
            val pad = (4 - (cur % 4)) % 4
            repeat(pad) { out.write(0) }
            val offset = out.size()
            out.write(bytes)
            return offset to bytes.size
        }

        fun toPaddedBytes(): ByteArray {
            val cur = out.size()
            val pad = (4 - (cur % 4)) % 4
            repeat(pad) { out.write(0) }
            return out.toByteArray()
        }
    }

    fun patch(glb: ByteArray, shellMode: ShellMode = ShellMode.OPAQUE): ByteArray {
        if (glb.size < 20) return glb
        val src = ByteBuffer.wrap(glb).order(ByteOrder.LITTLE_ENDIAN)
        if (src.int != MAGIC) return glb
        src.int // version
        src.int // total length
        var jsonBytes: ByteArray? = null
        var binBytes: ByteArray? = null
        while (src.remaining() >= 8) {
            val len = src.int
            val type = src.int
            if (len < 0 || len > src.remaining()) break
            val chunk = ByteArray(len).also { src.get(it) }
            when (type) {
                CHUNK_JSON -> jsonBytes = chunk
                CHUNK_BIN -> binBytes = chunk
            }
        }
        val json = jsonBytes?.let {
            runCatching { JSONObject(String(it, StandardCharsets.UTF_8).trimEnd('\u0000', ' ')) }.getOrNull()
        } ?: return glb
        val materials = json.optJSONArray("materials") ?: return glb
        val oldBin = binBytes ?: return glb
        val buffers = json.optJSONArray("buffers") ?: return glb
        if (buffers.length() == 0) return glb
        val views = json.optJSONArray("bufferViews") ?: JSONArray().also { json.put("bufferViews", it) }

        val hasLabel = (0 until materials.length()).any { materials.optJSONObject(it)?.optString("name") == "label" }
        val patchShell = hasLabel || shellMode != ShellMode.OPAQUE

        val binAppender = BinAppender(oldBin)
        var changed = false
        val shellMatIndices = mutableSetOf<Int>()

        for (i in 0 until materials.length()) {
            val mat = materials.optJSONObject(i) ?: continue
            when (mat.optString("name")) {
                "label" -> {
                    val pbr = mat.optJSONObject("pbrMetallicRoughness") ?: JSONObject().also {
                        mat.put("pbrMetallicRoughness", it)
                    }
                    if (!pbr.has("baseColorTexture")) {
                        val imageIndex = addImage(json, binAppender, WHITE_PNG)
                        val textureIndex = addTexture(json, imageIndex, wrap = 33071)
                        pbr.put("baseColorTexture", JSONObject().put("index", textureIndex))
                        changed = true
                    }
                    val extensions = mat.optJSONObject("extensions") ?: JSONObject().also { mat.put("extensions", it) }
                    if (!extensions.has("KHR_materials_unlit")) {
                        extensions.put("KHR_materials_unlit", JSONObject())
                        changed = true
                    }
                    val used = json.optJSONArray("extensionsUsed") ?: JSONArray().also { json.put("extensionsUsed", it) }
                    var listed = false
                    for (u in 0 until used.length()) if (used.optString(u) == "KHR_materials_unlit") listed = true
                    if (!listed) {
                        used.put("KHR_materials_unlit")
                        changed = true
                    }
                }
                "shell" -> if (patchShell) {
                    shellMatIndices += i
                    if (!mat.has("emissiveFactor")) {
                        mat.put("emissiveFactor", JSONArray(listOf(0.0, 0.0, 0.0)))
                        changed = true
                    }
                    if (shellMode == ShellMode.BLEND) {
                        if (mat.optString("alphaMode") != "BLEND") {
                            mat.put("alphaMode", "BLEND")
                            changed = true
                        }
                        if (!mat.optBoolean("doubleSided", false)) {
                            mat.put("doubleSided", true)
                            changed = true
                        }
                    } else if (shellMode == ShellMode.GLITTER) {
                        if (!mat.has("normalTexture")) {
                            val imageIndex = addImage(json, binAppender, FLAT_NORMAL_PNG)
                            val textureIndex = addTexture(json, imageIndex, wrap = 10497) // REPEAT
                            mat.put("normalTexture", JSONObject().put("index", textureIndex).put("scale", 1.0))
                            changed = true
                        }
                    }
                }
            }
        }

        if (shellMode == ShellMode.GLITTER && shellMatIndices.isNotEmpty()) {
            if (ensureShellTexCoord0(json, oldBin, binAppender, shellMatIndices)) {
                changed = true
            }
        }

        if (!changed) return glb

        val newBinPadded = binAppender.toPaddedBytes()
        buffers.getJSONObject(0).put("byteLength", newBinPadded.size)

        val jsonOut = json.toString().replace("\\/", "/").toByteArray(StandardCharsets.UTF_8)
        val jsonPadded = jsonOut.copyOf((jsonOut.size + 3) and 3.inv())
        for (i in jsonOut.size until jsonPadded.size) jsonPadded[i] = ' '.code.toByte()
        val total = 12 + 8 + jsonPadded.size + 8 + newBinPadded.size
        val out = ByteBuffer.allocate(total).order(ByteOrder.LITTLE_ENDIAN)
        out.putInt(MAGIC).putInt(2).putInt(total)
        out.putInt(jsonPadded.size).putInt(CHUNK_JSON).put(jsonPadded)
        out.putInt(newBinPadded.size).putInt(CHUNK_BIN).put(newBinPadded)
        return out.array()
    }

    private fun ensureShellTexCoord0(
        json: JSONObject,
        oldBin: ByteArray,
        binAppender: BinAppender,
        shellMatIndices: Set<Int>,
    ): Boolean {
        val meshes = json.optJSONArray("meshes") ?: return false
        val accessors = json.optJSONArray("accessors") ?: return false
        val views = json.optJSONArray("bufferViews") ?: return false
        var modified = false

        for (mi in 0 until meshes.length()) {
            val prims = meshes.optJSONObject(mi)?.optJSONArray("primitives") ?: continue
            for (pi in 0 until prims.length()) {
                val prim = prims.optJSONObject(pi) ?: continue
                if (!prim.has("material") || prim.getInt("material") !in shellMatIndices) continue
                val attrs = prim.optJSONObject("attributes") ?: continue
                if (attrs.has("TEXCOORD_0") || !attrs.has("POSITION")) continue

                val posAcc = accessors.optJSONObject(attrs.getInt("POSITION")) ?: continue
                val posBv = views.optJSONObject(posAcc.optInt("bufferView", -1)) ?: continue
                if (posAcc.optInt("componentType") != 5126 || posAcc.optString("type") != "VEC3") continue

                val count = posAcc.optInt("count", 0)
                if (count <= 0) continue
                val baseOffset = posBv.optInt("byteOffset", 0) + posAcc.optInt("byteOffset", 0)
                val stride = posBv.optInt("byteStride", 12).coerceAtLeast(12)
                if (baseOffset + (count - 1) * stride + 12 > oldBin.size) continue

                val srcBuf = ByteBuffer.wrap(oldBin).order(ByteOrder.LITTLE_ENDIAN)
                val xs = FloatArray(count)
                val ys = FloatArray(count)
                var minX = Float.POSITIVE_INFINITY
                var maxX = Float.NEGATIVE_INFINITY
                var minY = Float.POSITIVE_INFINITY
                var maxY = Float.NEGATIVE_INFINITY
                for (v in 0 until count) {
                    val off = baseOffset + v * stride
                    val x = srcBuf.getFloat(off)
                    val y = srcBuf.getFloat(off + 4)
                    xs[v] = x
                    ys[v] = y
                    if (x < minX) minX = x
                    if (x > maxX) maxX = x
                    if (y < minY) minY = y
                    if (y > maxY) maxY = y
                }
                val spanX = (maxX - minX).takeIf { it > 1e-6f } ?: 1f
                val spanY = (maxY - minY).takeIf { it > 1e-6f } ?: 1f

                val uvBytes = ByteBuffer.allocate(count * 8).order(ByteOrder.LITTLE_ENDIAN)
                for (v in 0 until count) {
                    uvBytes.putFloat((xs[v] - minX) / spanX)
                    uvBytes.putFloat((ys[v] - minY) / spanY)
                }

                val (uvOff, uvLen) = binAppender.append(uvBytes.array())
                val uvBvIdx = views.length()
                views.put(
                    JSONObject()
                        .put("buffer", 0)
                        .put("byteOffset", uvOff)
                        .put("byteLength", uvLen)
                        .put("target", 34962),
                )
                val uvAccIdx = accessors.length()
                accessors.put(
                    JSONObject()
                        .put("bufferView", uvBvIdx)
                        .put("componentType", 5126)
                        .put("count", count)
                        .put("type", "VEC2")
                        .put("min", JSONArray(listOf(0.0, 0.0)))
                        .put("max", JSONArray(listOf(1.0, 1.0))),
                )
                attrs.put("TEXCOORD_0", uvAccIdx)
                modified = true
            }
        }
        return modified
    }

    private fun addImage(json: JSONObject, binAppender: BinAppender, png: ByteArray): Int {
        val views = json.getJSONArray("bufferViews")
        val (offset, len) = binAppender.append(png)
        val viewIndex = views.length()
        views.put(
            JSONObject().put("buffer", 0).put("byteOffset", offset).put("byteLength", len),
        )
        val images = json.optJSONArray("images") ?: JSONArray().also { json.put("images", it) }
        val imageIndex = images.length()
        images.put(JSONObject().put("bufferView", viewIndex).put("mimeType", "image/png"))
        return imageIndex
    }

    private fun addTexture(json: JSONObject, imageIndex: Int, wrap: Int): Int {
        val samplers = json.optJSONArray("samplers") ?: JSONArray().also { json.put("samplers", it) }
        val samplerIndex = samplers.length()
        samplers.put(
            JSONObject().put("magFilter", 9729).put("minFilter", 9729).put("wrapS", wrap).put("wrapT", wrap),
        )
        val textures = json.optJSONArray("textures") ?: JSONArray().also { json.put("textures", it) }
        val textureIndex = textures.length()
        textures.put(JSONObject().put("sampler", samplerIndex).put("source", imageIndex))
        return textureIndex
    }
}
