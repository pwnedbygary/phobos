package com.phobos.emulator.util

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class DriverDownloadTest {
    private fun asset(tag: String, name: String, dir: String = tag) = DriverAsset(
        tag = tag,
        name = name,
        url = "https://example.com/$dir/$name",
        size = 100L,
        publishedAt = "2026-12-01T00:00:00Z",
    )

    private fun downloadFor(asset: DriverAsset, downloaded: Long = 0L, total: Long = -1L) =
        DriverDownload(asset.url, asset.name, downloaded, total)

    // GitHub release v27-r4 publishes several Turnip packages under the same tag.
    private val oneUi = asset("v27-r4", "Turnip_v27.0.0-R4-Oneui.zip")
    private val unified = asset("v27-r4", "Turnip_v27.0.0-R4-Unified.zip")
    private val plain = asset("v27-r4", "Turnip_v27.0.0-R4.zip")

    @Test fun downloadMatchesOnlyTheAssetItStartedForInAMultiAssetRelease() {
        val active = downloadFor(unified)
        assertTrue(active.isForAsset(unified))
        assertFalse(active.isForAsset(oneUi))
        assertFalse(active.isForAsset(plain))
    }

    @Test fun sameFilenameAcrossDifferentReleaseTagsMatchesOnlyTheExactUrl() {
        val older = asset("v27-r3", "Turnip_v27.0.0.zip")
        val newer = asset("v27-r4", "Turnip_v27.0.0.zip")
        val active = downloadFor(newer)
        assertTrue(active.isForAsset(newer))
        assertFalse(active.isForAsset(older))
    }

    @Test fun fractionIsNullWhenTotalIsUnknownOrNotPositive() {
        assertNull(downloadFor(plain, downloaded = 50L, total = -1L).fractionOrNull())
        assertNull(downloadFor(plain, downloaded = 50L, total = 0L).fractionOrNull())
    }

    @Test fun fractionReportsMidDownloadProgress() {
        assertEquals(0.25f, downloadFor(plain, downloaded = 25L, total = 100L).fractionOrNull()!!, 0.0001f)
        assertEquals(0.5f, downloadFor(plain, downloaded = 50L, total = 100L).fractionOrNull()!!, 0.0001f)
    }

    @Test fun fractionIsClampedToZeroAndOne() {
        assertEquals(0f, downloadFor(plain, downloaded = -10L, total = 100L).fractionOrNull()!!, 0.0f)
        assertEquals(1f, downloadFor(plain, downloaded = 150L, total = 100L).fractionOrNull()!!, 0.0f)
    }
}
