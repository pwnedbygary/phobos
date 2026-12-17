package com.phobos.emulator.util

import android.util.Log
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.net.HttpURLConnection
import java.net.URL

/**
 * GitHub-backed GPU driver downloader (Turnip / AdrenoTools / Mesa builds).
 *
 * Mirrors the source list and flow used by Mupen64PlusAE-Turnip, adapted to
 * Phobos: drivers are plain .so packages (or .zip/.apk containing a .so) that
 * the core loads via the custom-driver path. Network calls use the built-in
 * HttpURLConnection + org.json so no extra dependency is required.
 */
data class DriverSource(
    val name: String,
    val description: String,
    val owner: String,
    val repo: String
)

data class DriverAsset(
    val tag: String,
    val name: String,
    val url: String,
    val size: Long,
    val publishedAt: String
)

/**
 * An in-flight driver download, keyed by the asset URL it started for so only that
 * asset shows progress even when sibling assets share the same release tag.
 */
data class DriverDownload(
    val assetUrl: String,
    val assetName: String,
    val downloaded: Long,
    val total: Long, // -1L when unknown
) {
    fun isForAsset(asset: DriverAsset): Boolean = assetUrl == asset.url
    fun fractionOrNull(): Float? =
        if (total > 0L) (downloaded.toFloat() / total.toFloat()).coerceIn(0f, 1f) else null
}

/**
 * A release tag with its digit runs collapsed. Repos publish several driver lines side by side
 * (StevenMXZ: Turnip "v26.3.0-R5", Turnip Gen8 "v36" and Qualcomm "v863.1_a7xx"), and a line keeps
 * its tag's shape from one release to the next.
 */
internal fun driverLine(tag: String): String = tag.replace(Regex("\\d+"), "#")

/**
 * The newest release in the installed driver's line that was published after it, or null. A newer
 * release in another line, such as a driver for another GPU generation, isn't an update.
 */
internal fun newerDriverRelease(installedTag: String, assets: List<DriverAsset>): DriverAsset? {
    val line = driverLine(installedTag)
    val sameLine = assets.filter { it.tag != "unknown" && driverLine(it.tag) == line }
    val installedAt = sameLine.firstOrNull { it.tag == installedTag }?.publishedAt
    return sameLine
        .filter { it.tag != installedTag && (installedAt == null || it.publishedAt > installedAt) }
        .maxByOrNull { it.publishedAt }
}

/** GitHub repos that publish Adreno/Mesa Turnip driver builds. */
val DRIVER_SOURCES = listOf(
    DriverSource("K11MCH1", "Classic AdrenoTools releases (Turnip v26.x, Qualcomm)", "K11MCH1", "AdrenoToolsDrivers"),
    DriverSource("StevenMXZ", "Scheduled Turnip builds (v26.2.x, Gen8)", "StevenMXZ", "Adreno-Tools-Drivers"),
    DriverSource("Banners-Turnip", "Daily Mesa main builds (v26.3.0)", "The412Banner", "Banners-Turnip"),
    DriverSource("Mr. Purple", "purple-turnip builds", "MrPurple666", "purple-turnip"),
    DriverSource("Whitebelyash", "freedreno CI builds", "whitebelyash", "AdrenoToolsDrivers"),
    DriverSource("nihui", "mesa-turnip-android-driver builds", "nihui", "mesa-turnip-android-driver"),
)

object DriverDownloader {
    private const val TAG = "PhobosDriver"
    private const val API = "https://api.github.com"

    /**
     * Fetches driver assets (zip/apk/adpkg) from the most recent releases of a
     * repo. Throws on HTTP/parse failure so the caller can surface a toast.
     */
    fun fetchAssets(source: DriverSource): List<DriverAsset> {
        val url = URL("$API/repos/${source.owner}/${source.repo}/releases?per_page=10")
        val conn = (url.openConnection() as HttpURLConnection).apply {
            requestMethod = "GET"
            setRequestProperty("Accept", "application/vnd.github+json")
            setRequestProperty("User-Agent", "Phobos")
            connectTimeout = 15000
            readTimeout = 15000
        }
        try {
            val code = conn.responseCode
            if (code != HttpURLConnection.HTTP_OK) {
                val body = runCatching { conn.inputStream.bufferedReader().readText() }.getOrDefault("")
                throw RuntimeException("GitHub API $code${if (body.isNotBlank()) ": $body" else ""}")
            }
            val releases = JSONArray(conn.inputStream.bufferedReader().readText())
            val assets = mutableListOf<DriverAsset>()
            for (i in 0 until releases.length()) {
                val rel = releases.optJSONObject(i) ?: continue
                val tag = rel.optString("tag_name", "unknown")
                val published = rel.optString("published_at", "")
                val arr = rel.optJSONArray("assets") ?: continue
                for (j in 0 until arr.length()) {
                    val a = arr.optJSONObject(j) ?: continue
                    val an = a.optString("name", "")
                    if (an.endsWith(".zip", true) || an.endsWith(".apk", true) || an.endsWith(".adpkg", true)) {
                        assets.add(
                            DriverAsset(
                                tag = tag,
                                name = an,
                                url = a.optString("browser_download_url", ""),
                                size = a.optLong("size", 0),
                                publishedAt = published
                            )
                        )
                    }
                }
            }
            return assets
        } finally {
            conn.disconnect()
        }
    }

    /**
     * Streams a driver package to [dest], reporting [downloaded]/[total] bytes
     * (total is -1 when the server omits Content-Length).
     */
    fun download(url: String, dest: File, onProgress: (downloaded: Long, total: Long) -> Unit) {
        val conn = (URL(url).openConnection() as HttpURLConnection).apply {
            requestMethod = "GET"
            setRequestProperty("User-Agent", "Phobos")
            connectTimeout = 15000
            readTimeout = 60000
        }
        try {
            val code = conn.responseCode
            if (code != HttpURLConnection.HTTP_OK) {
                throw RuntimeException("Download HTTP $code")
            }
            val total = conn.contentLengthLong.coerceAtLeast(-1)
            var downloaded = 0L
            conn.inputStream.use { input ->
                FileOutputStream(dest).use { out ->
                    val buf = ByteArray(8192)
                    var read: Int
                    while (input.read(buf).also { read = it } != -1) {
                        out.write(buf, 0, read)
                        downloaded += read
                        onProgress(downloaded, total)
                    }
                }
            }
            Log.i(TAG, "Downloaded ${dest.name} ($downloaded bytes)")
        } finally {
            conn.disconnect()
        }
    }
}
