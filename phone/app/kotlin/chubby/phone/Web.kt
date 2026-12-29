package chubby.phone

import android.graphics.BitmapFactory
import androidx.annotation.Keep
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import okhttp3.Dns
import okhttp3.OkHttpClient
import okhttp3.Request
import org.json.JSONObject
import java.net.Proxy
import java.net.UnknownHostException
import java.util.concurrent.TimeUnit

internal data class Card(val title: String, val image: ImageBitmap?, val author: String = "", val description: String = "")

@Keep
internal object Web {
    const val key = "autoWebPreviews"
    init { System.loadLibrary("chubby") }

    external fun eligible(url: String): Boolean
    external fun allowed(ip: ByteArray): Boolean
    external fun card(url: String, html: ByteArray): ByteArray

    private val client by lazy {
        OkHttpClient.Builder().proxy(Proxy.NO_PROXY).followRedirects(false)
            .callTimeout(6, TimeUnit.SECONDS)
            .dns(object : Dns {
                override fun lookup(hostname: String) = Dns.SYSTEM.lookup(hostname).filter { it.address.size == 4 }.also {
                    if (it.isEmpty() || it.any { ip -> !allowed(ip.address) }) throw UnknownHostException()
                }
            }).build()
    }

    private fun fetch(url: String, image: Boolean): ByteArray {
        require(eligible(url))
        val request = Request.Builder().url(url).header("Accept-Encoding", "identity").build()
        client.newCall(request).execute().use { response ->
            require(response.code == 200)
            val type = response.body.contentType()?.let { it.type + "/" + it.subtype }
            require(if (image) type == "image/png" || type == "image/jpeg" else type == "text/html")
            val limit = if (image) 1024 * 1024 else 192 * 1024
            val source = response.body.source()
            val full = source.request(limit + 1L)
            require(!image || !full)
            return source.readByteArray(minOf(source.buffer.size, limit.toLong()))
        }
    }

    private fun picture(url: String): ImageBitmap? = runCatching {
        val bytes = fetch(url, true)
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
        require(bounds.outMimeType in setOf("image/jpeg", "image/png"))
        require(bounds.outWidth in 48..4096 && bounds.outHeight in 48..4096 && bounds.outWidth * bounds.outHeight <= 8000000)
        bounds.inJustDecodeBounds = false
        bounds.inSampleSize = 1
        while (maxOf(bounds.outWidth, bounds.outHeight) / bounds.inSampleSize > 960) bounds.inSampleSize *= 2
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)?.asImageBitmap()
    }.getOrNull()

    fun load(url: String): Card? = runCatching {
        val info = JSONObject(String(card(url, fetch(url, false)), Charsets.UTF_8))
        val image = info.getString("image").takeIf { it.isNotEmpty() }?.let(::picture)
        Card(info.getString("title"), image, description = info.getString("description"))
            .takeIf { it.title.isNotBlank() || it.description.isNotBlank() || image != null }
    }.getOrNull()
}
