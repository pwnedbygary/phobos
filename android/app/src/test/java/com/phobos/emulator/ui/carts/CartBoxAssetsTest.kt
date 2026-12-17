package com.phobos.emulator.ui.carts

import com.phobos.emulator.launch.LaunchSystems
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder

class CartBoxAssetsTest {

    private fun boxesDir(): File = File("src/main/assets/carts/boxes")

    private fun parseGlb(file: File): Pair<JSONObject, ByteBuffer> {
        val bytes = file.readBytes()
        assertTrue("${file.path} too small to be a GLB", bytes.size >= 28)
        val header = ByteBuffer.wrap(bytes, 0, 20).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals("Bad GLB magic in ${file.path}", 0x46546C67, header.int)
        assertEquals("Expected glTF 2.0 in ${file.path}", 2, header.int)
        val totalLen = header.int
        assertEquals("Truncated GLB in ${file.path}", bytes.size, totalLen)
        val jsonLen = header.int
        val jsonType = header.int
        assertEquals("Expected JSON chunk in ${file.path}", 0x4E4F534A, jsonType)
        val json = JSONObject(String(bytes, 20, jsonLen, Charsets.UTF_8))

        val binHeaderOffset = 20 + jsonLen
        val binHeader = ByteBuffer.wrap(bytes, binHeaderOffset, 8).order(ByteOrder.LITTLE_ENDIAN)
        val binLen = binHeader.int
        val binType = binHeader.int
        assertEquals("Expected BIN chunk in ${file.path}", 0x004E4942, binType)
        val binBuf = ByteBuffer.wrap(bytes, binHeaderOffset + 8, binLen).slice().order(ByteOrder.LITTLE_ENDIAN)
        return json to binBuf
    }

    @Test
    fun everyLaunchSystemMapsToExistingBoxGlb() {
        val dir = boxesDir()
        assertTrue("Missing boxes dir ${dir.path}", dir.isDirectory)
        for (system in LaunchSystems.systemNames) {
            val shape = CartShapes.boxShape(system)
            val file = File(dir, "$shape.glb")
            assertTrue("System '$system' mapped to missing box GLB ${file.path}", file.exists())
        }
    }

    @Test
    fun allBoxGlbsAreValidGltf2WithShellAndUprightPlusZLabel() {
        val expected = listOf("box_psp", "box_jewel", "box_wide", "box_square", "box_tall")
        val dir = boxesDir()
        for (id in expected) {
            val file = File(dir, "$id.glb")
            assertTrue("Missing box GLB ${file.path}", file.exists())
            val (json, bin) = parseGlb(file)

            val required = json.optJSONArray("extensionsRequired")
            assertTrue("$id must not declare extensionsRequired", required == null || required.length() == 0)

            val materials = json.getJSONArray("materials")
            val matNames = (0 until materials.length()).map { materials.getJSONObject(it).optString("name") }
            assertTrue("$id missing 'shell' material", "shell" in matNames)
            assertTrue("$id missing 'label' material", "label" in matNames)

            val labelMatIdx = matNames.indexOf("label")
            val prims = json.getJSONArray("meshes").getJSONObject(0).getJSONArray("primitives")
            val labelPrim = (0 until prims.length())
                .map { prims.getJSONObject(it) }
                .firstOrNull { it.getInt("material") == labelMatIdx }
            assertTrue("$id missing primitive with 'label' material", labelPrim != null)

            val attrs = labelPrim!!.getJSONObject("attributes")
            val accessors = json.getJSONArray("accessors")
            val bufferViews = json.getJSONArray("bufferViews")

            fun readVec(accIdx: Int, comps: Int): List<FloatArray> {
                val acc = accessors.getJSONObject(accIdx)
                val bv = bufferViews.getJSONObject(acc.getInt("bufferView"))
                val off = bv.optInt("byteOffset", 0) + acc.optInt("byteOffset", 0)
                val count = acc.getInt("count")
                return List(count) { i ->
                    FloatArray(comps) { c -> bin.getFloat(off + (i * comps + c) * 4) }
                }
            }

            val positions = readVec(attrs.getInt("POSITION"), 3)
            val normals = readVec(attrs.getInt("NORMAL"), 3)
            val uvs = readVec(attrs.getInt("TEXCOORD_0"), 2)
            assertEquals("$id label quad should have 4 vertices", 4, positions.size)

            val minX = positions.minOf { it[0] }
            val maxX = positions.maxOf { it[0] }
            val minY = positions.minOf { it[1] }
            val maxY = positions.maxOf { it[1] }
            for (i in positions.indices) {
                val n = normals[i]
                assertEquals("$id label normal X", 0f, n[0], 1e-4f)
                assertEquals("$id label normal Y", 0f, n[1], 1e-4f)
                assertEquals("$id label normal Z", 1f, n[2], 1e-4f)

                val uv = uvs[i]
                assertTrue("$id u=${uv[0]} out of [0,1]", uv[0] in 0f..1f)
                assertTrue("$id v=${uv[1]} out of [0,1]", uv[1] in 0f..1f)
                if (positions[i][0] < (minX + maxX) / 2f) {
                    assertEquals("$id left vertex should have u=0", 0f, uv[0], 1e-4f)
                } else {
                    assertEquals("$id right vertex should have u=1", 1f, uv[0], 1e-4f)
                }
                // CartMaterials.texture() flips bitmap rows, so top (+Y) must be v=1 and bottom (-Y) v=0
                if (positions[i][1] > (minY + maxY) / 2f) {
                    assertEquals("$id top vertex should have v=1", 1f, uv[1], 1e-4f)
                } else {
                    assertEquals("$id bottom vertex should have v=0", 0f, uv[1], 1e-4f)
                }
            }
        }
    }
}
