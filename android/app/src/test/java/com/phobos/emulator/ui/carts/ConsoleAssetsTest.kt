package com.phobos.emulator.ui.carts

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest

class ConsoleAssetsTest {

    private val shippedConsoleIds = listOf(
        "gb", "gba", "gba_sp", "gbc", "mastersystem", "megadrive", "n64", "nes", "psp", "psx", "snes",
        "atari2600", "gamegear"
    )

    private fun assetsRoot(): File = File("src/main/assets/carts")
    private fun repoRoot(): File = File("../..")

    private fun parseGlbJson(file: File): JSONObject {
        val bytes = file.readBytes()
        assertTrue("${file.path} too small to be a GLB", bytes.size >= 28)
        val header = ByteBuffer.wrap(bytes, 0, 20).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals("Bad GLB magic in ${file.path}", 0x46546C67, header.int)
        assertEquals("Expected glTF 2.0 in ${file.path}", 2, header.int)
        val totalLen = header.int
        assertEquals("Truncated GLB in ${file.path}", bytes.size, totalLen)
        val chunkLen = header.int
        val chunkType = header.int
        assertEquals("Expected JSON chunk in ${file.path}", 0x4E4F534A, chunkType)
        assertTrue("${file.path} JSON chunk out of range", 20 + chunkLen <= bytes.size)
        return JSONObject(String(bytes, 20, chunkLen, Charsets.UTF_8))
    }

    private fun assertNoExternalImageUris(file: File, json: JSONObject) {
        val images = json.optJSONArray("images") ?: return
        for (i in 0 until images.length()) {
            val img = images.getJSONObject(i)
            assertTrue("${file.path} image[$i] must not have external uri", !img.has("uri"))
        }
    }

    private fun assertNoRequiredExtensions(file: File, json: JSONObject) {
        val required = json.optJSONArray("extensionsRequired") ?: return
        assertEquals(
            "${file.path} must not declare extensionsRequired (found $required)",
            0,
            required.length(),
        )
    }

    private fun sha256Hex(bytes: ByteArray): String =
        MessageDigest.getInstance("SHA-256")
            .digest(bytes)
            .joinToString("") { "%02x".format(it) }

    private fun materialNames(json: JSONObject): Set<String> {
        val mats = json.optJSONArray("materials") ?: return emptySet()
        return (0 until mats.length())
            .map { mats.getJSONObject(it) }
            .filter { it.has("name") }
            .map { it.getString("name") }
            .toSet()
    }

    @Test fun allShippedConsoleGlbsAreSelfContainedAndValid() {
        val consolesDir = File(assetsRoot(), "consoles")
        for (id in shippedConsoleIds) {
            val file = File(consolesDir, "$id.glb")
            assertTrue("Missing console GLB: ${file.path}", file.exists())
            val json = parseGlbJson(file)
            assertTrue("${file.path} has no meshes", (json.optJSONArray("meshes")?.length() ?: 0) > 0)
            assertNoExternalImageUris(file, json)
            assertNoRequiredExtensions(file, json)
        }

        for (spec in ConsoleModels.allSpecs()) {
            val id = spec.modelId ?: continue
            val file = File(consolesDir, "$id.glb")
            assertTrue("ConsoleModels refers to missing GLB ${file.path}", file.exists())
        }
    }

    @Test fun shippedConsoleGlbsMatchManifest() {
        val manifestFile = File(repoRoot(), "tools/cartouche/MANIFEST.json")
        assertTrue("Missing manifest: ${manifestFile.path}", manifestFile.exists())
        val manifest = JSONObject(manifestFile.readText())
        val manifestIds = mutableSetOf<String>()

        for (section in listOf("imported_consoles", "godot_exported_consoles", "custom_consoles")) {
            val entries = manifest.getJSONArray(section)
            for (i in 0 until entries.length()) {
                val entry = entries.getJSONObject(i)
                val id = entry.getString("id")
                manifestIds.add(id)
                val output = entry.getString("output")
                val file = File(repoRoot(), output)
                assertTrue("Manifest $section[$i] ($id) missing file ${file.path}", file.exists())
                val bytes = file.readBytes()
                if (entry.has("bytes")) {
                    assertEquals("Byte size mismatch for $id (${file.path})", entry.getInt("bytes"), bytes.size)
                }
                if (entry.has("sha256")) {
                    assertEquals("SHA-256 mismatch for $id (${file.path})", entry.getString("sha256"), sha256Hex(bytes))
                }
            }
        }

        for (id in shippedConsoleIds) {
            assertTrue("Shipped console '$id' is missing from MANIFEST.json", id in manifestIds)
        }
    }

    @Test fun cartoucheExportedMediaGlbsMatchMaterialContract() {
        val cartShapes = listOf("famicom", "sfc", "gb", "gbc", "gba", "n64", "sms", "md")
        for (shape in cartShapes) {
            val file = File(assetsRoot(), "carts/$shape.glb")
            assertTrue("Missing cart GLB: ${file.path}", file.exists())
            val json = parseGlbJson(file)
            assertNoExternalImageUris(file, json)
            val names = materialNames(json)
            assertTrue("${file.path} missing 'label' material (found $names)", "label" in names)
            assertTrue("${file.path} missing 'shell' material (found $names)", "shell" in names)
        }

        val discShapes = listOf("psx", "cd")
        for (shape in discShapes) {
            val file = File(assetsRoot(), "discs/$shape.glb")
            assertTrue("Missing disc GLB: ${file.path}", file.exists())
            val json = parseGlbJson(file)
            assertNoExternalImageUris(file, json)
            val names = materialNames(json)
            assertTrue("${file.path} missing 'label' material (found $names)", "label" in names)
            assertTrue("${file.path} missing 'disc' material (found $names)", "disc" in names)
            assertTrue("${file.path} missing 'hub' material (found $names)", "hub" in names)
        }
    }
}
