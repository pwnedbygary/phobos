package com.phobos.emulator.art

import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.FileNotFoundException
import java.util.zip.GZIPOutputStream

class BundledLabelIndexTest {
    @After
    fun tearDown() {
        BundledLabelIndex.resetForTest()
    }

    private val sampleJson =
        """{"base":"https://images.launchbox-app.com/","index":{"gb":{"tetris":[["tetris.png","US","c"]]}}}"""

    private fun gzip(bytes: ByteArray): ByteArray = ByteArrayOutputStream().apply {
        GZIPOutputStream(this).use { it.write(bytes) }
    }.toByteArray()

    @Test
    fun loadsUncompressedJsonFirstAsPackagedByAapt2() {
        BundledLabelIndex.resetForTest()
        val asked = mutableListOf<String>()
        val index = BundledLabelIndex.load(
            openAsset = { path ->
                asked += path
                if (path == BundledLabelIndex.ASSET_UNCOMPRESSED) {
                    ByteArrayInputStream(sampleJson.toByteArray(Charsets.UTF_8))
                } else {
                    throw FileNotFoundException(path)
                }
            },
            log = {},
        )
        assertNotNull(index)
        assertEquals(listOf(BundledLabelIndex.ASSET_UNCOMPRESSED), asked)
        assertEquals(1, index!!.entries)
        assertTrue(BundledLabelIndex.state.value is BundledLabelIndex.State.Ready)
    }

    @Test
    fun fallsBackToGzippedAssetWhenUncompressedIsMissing() {
        BundledLabelIndex.resetForTest()
        val asked = mutableListOf<String>()
        val gzBytes = gzip(sampleJson.toByteArray(Charsets.UTF_8))
        val index = BundledLabelIndex.load(
            openAsset = { path ->
                asked += path
                when (path) {
                    BundledLabelIndex.ASSET_UNCOMPRESSED -> throw FileNotFoundException(path)
                    BundledLabelIndex.ASSET -> ByteArrayInputStream(gzBytes)
                    else -> throw FileNotFoundException(path)
                }
            },
            log = {},
        )
        assertNotNull(index)
        assertEquals(listOf(BundledLabelIndex.ASSET_UNCOMPRESSED, BundledLabelIndex.ASSET), asked)
        assertEquals(1, index!!.entries)
        assertTrue(BundledLabelIndex.state.value is BundledLabelIndex.State.Ready)
    }

    @Test
    fun loadsRealBundledLabelsJsonGzFromRepoAssets() {
        BundledLabelIndex.resetForTest()
        val candidates = listOf(
            File("src/main/assets/carts/labels.json.gz"),
            File("android/app/src/main/assets/carts/labels.json.gz"),
        )
        val assetFile = candidates.firstOrNull { it.isFile }
            ?: error("Could not locate src/main/assets/carts/labels.json.gz from ${File(".").absolutePath}")

        val index = BundledLabelIndex.load(
            openAsset = { path ->
                when (path) {
                    BundledLabelIndex.ASSET_UNCOMPRESSED -> throw FileNotFoundException(path)
                    BundledLabelIndex.ASSET -> assetFile.inputStream()
                    else -> throw FileNotFoundException(path)
                }
            },
            log = {},
        )
        assertNotNull(index)
        assertTrue("real bundled index has entries", index!!.entries > 1000)
        val state = BundledLabelIndex.state.value as BundledLabelIndex.State.Ready
        assertEquals(index.entries, state.entries)
    }

    @Test
    fun recordsUnavailableAndLogsWhenBothAssetsAreMissing() {
        BundledLabelIndex.resetForTest()
        val logs = mutableListOf<String>()
        val index = BundledLabelIndex.load(
            openAsset = { path -> throw FileNotFoundException(path) },
            log = { logs += it },
        )
        assertNull(index)
        assertTrue(BundledLabelIndex.state.value is BundledLabelIndex.State.Unavailable)
        assertTrue(logs.any { "unavailable" in it })
    }
}
