package com.phobos.emulator.ui.carts

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder

class CartShellFinishTest {

    private fun cartsDir(): File = File("src/main/assets/carts/carts")

    private fun parseGlbJson(bytes: ByteArray): JSONObject {
        val header = ByteBuffer.wrap(bytes, 0, 20).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(0x46546C67, header.int)
        assertEquals(2, header.int)
        assertEquals(bytes.size, header.int)
        val jsonLen = header.int
        assertEquals(0x4E4F534A, header.int)
        return JSONObject(String(bytes, 20, jsonLen, Charsets.UTF_8))
    }

    @Test
    fun blendPatchSetsAlphaModeDoubleSidedAndEmissiveWhileKeepingLabel() {
        val dir = cartsDir()
        for (name in listOf("sfc.glb", "gb.glb", "tape.glb")) {
            val file = File(dir, name)
            assertTrue("Missing ${file.path}", file.exists())
            val patched = CartGlbLabelPatch.patch(file.readBytes(), CartGlbLabelPatch.ShellMode.BLEND)
            val json = parseGlbJson(patched)

            val required = json.optJSONArray("extensionsRequired")
            assertTrue("$name must have no extensionsRequired", required == null || required.length() == 0)

            val mats = json.getJSONArray("materials")
            val shell = (0 until mats.length()).map { mats.getJSONObject(it) }.first { it.optString("name") == "shell" }
            assertEquals("BLEND", shell.optString("alphaMode"))
            assertTrue(shell.optBoolean("doubleSided", false))
            assertTrue(shell.has("emissiveFactor"))

            val label = (0 until mats.length()).map { mats.getJSONObject(it) }.first { it.optString("name") == "label" }
            assertTrue(label.getJSONObject("pbrMetallicRoughness").has("baseColorTexture"))
        }
    }

    @Test
    fun glitterPatchAddsNormalTextureAndEnsuresTexCoord0AcrossAll16Carts() {
        val files = cartsDir().listFiles { f -> f.isFile && f.name.endsWith(".glb") }?.sortedBy { it.name }.orEmpty()
        assertEquals("Expected 16 cart GLBs", 16, files.size)
        for (file in files) {
            val patched = CartGlbLabelPatch.patch(file.readBytes(), CartGlbLabelPatch.ShellMode.GLITTER)
            val json = parseGlbJson(patched)

            val required = json.optJSONArray("extensionsRequired")
            assertTrue("${file.name} must have no extensionsRequired", required == null || required.length() == 0)

            val mats = json.getJSONArray("materials")
            val shellIndices = mutableSetOf<Int>()
            for (i in 0 until mats.length()) {
                val mat = mats.getJSONObject(i)
                if (mat.optString("name") == "shell") {
                    shellIndices += i
                    assertTrue("${file.name} shell missing normalTexture", mat.has("normalTexture"))
                    assertTrue("${file.name} shell missing emissiveFactor", mat.has("emissiveFactor"))
                    assertFalse("${file.name} glitter shell should not be BLEND", mat.optString("alphaMode") == "BLEND")
                }
            }
            assertTrue("${file.name} missing shell material", shellIndices.isNotEmpty())

            val meshes = json.getJSONArray("meshes")
            for (mi in 0 until meshes.length()) {
                val prims = meshes.getJSONObject(mi).getJSONArray("primitives")
                for (pi in 0 until prims.length()) {
                    val prim = prims.getJSONObject(pi)
                    if (prim.has("material") && prim.getInt("material") in shellIndices) {
                        val attrs = prim.getJSONObject("attributes")
                        assertTrue("${file.name} shell primitive missing TEXCOORD_0", attrs.has("TEXCOORD_0"))
                    }
                }
            }
        }
    }

    @Test
    fun finishRoughnessKeepsOrderingAcrossAllWearLevels() {
        for (wear in 0..3) {
            val clear = CartMaterials.finishRoughness("clear", wear)
            val translucent = CartMaterials.finishRoughness("translucent", wear)
            val glitter = CartMaterials.finishRoughness("glitter", wear)
            val metallic = CartMaterials.finishRoughness("metallic", wear)
            val solid = CartMaterials.finishRoughness("solid", wear)
            assertTrue("wear=$wear: clear ($clear) < translucent ($translucent)", clear < translucent)
            assertTrue("wear=$wear: translucent ($translucent) < glitter ($glitter)", translucent < glitter)
            assertTrue("wear=$wear: glitter ($glitter) < metallic ($metallic)", glitter < metallic)
            assertTrue("wear=$wear: metallic ($metallic) < solid ($solid)", metallic < solid)
        }
    }

    @Test
    fun glowEmissiveIsLuminousAndScaledByColor() {
        val redGlow = CartMaterials.glowEmissive("#e03030")
        assertTrue(redGlow[0] > redGlow[1] && redGlow[0] > redGlow[2])
        assertTrue(redGlow[0] > 0.5f)

        val darkGlow = CartMaterials.glowEmissive("#1d1d21")
        assertTrue("dark shell lifts to phosphor green glow", darkGlow[1] > 0.5f)
    }
}
