package chubby.hive

import android.content.ClipData
import android.content.ClipDescription
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BlendMode
import android.graphics.Color
import android.graphics.ImageDecoder
import android.graphics.PixelFormat
import android.net.Uri
import android.os.PersistableBundle
import androidx.core.content.FileProvider
import java.io.DataInputStream
import java.io.EOFException
import java.io.File
import java.io.IOException
import java.net.Socket
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.Semaphore
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread
import kotlin.math.sqrt
import org.json.JSONArray
import org.json.JSONObject

/**
 * The clipboard of this phone and the one of the PC it watches, see features/clipboard/Copy.cpp. It goes along with the user as between two PCs, with texts and pictures. Files stay
 * on the PC. [me] and [pc] are their names in the Hive.
 */
class Clipboard(private val app: Context, private val me: String, private val pc: String, door: () -> Socket?) : Conversation(door) {
    private val board = app.getSystemService(ClipboardManager::class.java)
    private val news = Semaphore(0)
    private val copied = ClipboardManager.OnPrimaryClipChangedListener(news::release)
    /** The copy that was in here last. It is already over there, came from there, or can't go there. The next stream shall not bring it again, as the PC may have a newer one. */
    private var seen
        get() = last[pc]
        set(copy) { if (copy == null) last.remove(pc) else last[pc] = copy }
    /** What the PC has from here, and whether that is secret. */
    private var lent: String? = null
    private var secret = false

    /** Whether the user is in the picture. Only then something goes either way, and only then Android shows this app the clipboard. */
    @Volatile var here = false
        set(now) {
            field = now
            news.release()
        }

    init {
        board.addPrimaryClipChangedListener(copied)
        begin()
    }


    override fun leave() {
        board.removePrimaryClipChangedListener(copied)
        news.release()
        talk.join(2000)
    }

    override fun converse(line: Socket) {
        val output = line.getOutputStream()
        fun say(words: JSONObject, data: List<ByteArray> = emptyList()) = synchronized(output) {
            output.write("${words.put("bytes", data.sumOf { it.size })}\n".toByteArray())
            data.forEach(output::write)
        }
        val answers = LinkedBlockingQueue<JSONObject>()
        /** Whether the PC did it. */
        fun ask(question: JSONObject, data: List<ByteArray> = emptyList()) = try {
            say(question.put("ask", 1), data)
            !(answers.poll(60, TimeUnit.SECONDS) ?: throw IOException("No answer")).has("problem")
        } catch (error: IOException) {
            line.close()
            false
        }
        fun clear() = lent?.let {
            if (ask(JSONObject().put("clear", it))) {
                lent = null
                seen = null
            }
        }

        say(JSONObject(mapOf("from" to me, "to" to pc)))
        thread {
            try {
                val input = DataInputStream(line.getInputStream().buffered())
                while (true) {
                    val words = input.words()
                    if (words.has("answer")) answers.put(words)
                    else if (words.has("ask")) say(JSONObject().put("answer", words.getInt("ask")).apply { if (!answer(words, input)) put("problem", "Not now") })
                }
            } catch (error: Throwable) { /* It is over, or the PC said nonsense, perhaps more than fits in here. */ } finally {
                line.close()
                answers.put(JSONObject().put("problem", "Gone"))
            }
        }
        var told: Boolean? = null
        while (!line.isClosed) {
            if (over) {
                // What is secret doesn't stay behind.
                if (secret) clear()
                return
            }
            if (told != here) {
                told = here
                say(JSONObject().put("here", told))
            }
            if (here) {
                val id = id()
                if (id == null) {
                    // Someone has cleared it, or has just left, which Android tells a little later.
                    Thread.sleep(200)
                    if (here && id() == null) clear()
                } else take(id)?.let { formats ->
                    val names = JSONArray(formats.map { (name, data) -> JSONArray(listOf(name, data.size)) })
                    if (ask(JSONObject(mapOf("copy" to id, "files" to false)).put("formats", names), formats.map { it.second })) {
                        lent = id
                        secret = formats[0].first == SECRET
                    } else synchronized(board) { if (seen == id) seen = null }
                }
            }
            // Whatever didn't work gets another try.
            news.tryAcquire(2, TimeUnit.SECONDS)
            news.drainPermits()
        }
    }

    /** Which copy is in here. It begins with where it came from first, and stays the same everywhere. */
    private fun id() = board.primaryClipDescription?.let { mark(it) ?: "$me.${it.timestamp}" }
    private fun mark(copy: ClipDescription) = copy.extras?.getString(MARK)

    /** What is in here, if it is new and can go to the PC, under the names it has there. */
    private fun take(id: String): List<Pair<String, ByteArray>>? = synchronized(board) {
        if (id == seen) return null
        seen = id
        if (id.startsWith("$pc.")) return null
        val clip = board.primaryClip ?: return null.also { seen = null }
        val item = clip.getItemAt(0)
        val content = when {
            item.text != null -> "text" to (item.text.toString().replace(Regex("\r?\n"), "\r\n") + '\u0000').toByteArray(Charsets.UTF_16LE)
            clip.description.hasMimeType("image/*") && item.uri != null -> "picture" to (try { dib(item.uri) } catch (error: Throwable) { return null })
            else -> return null
        }
        return if (clip.description.extras?.getBoolean(ClipDescription.EXTRA_IS_SENSITIVE) == true) listOf(SECRET to ByteArray(4), content) else listOf(content)
    }

    /** What the PC wants or brings. False if it should try again. */
    private fun answer(question: JSONObject, input: DataInputStream): Boolean {
        // Only what came from a PC, never what the user has copied here.
        if (question.has("clear")) return here.also { if (it && board.primaryClipDescription?.let(::mark) == question.getString("clear")) board.clearPrimaryClip() }
        val formats = question.getJSONArray("formats")
        var kind = ""
        var data = ByteArray(0)
        var secret = false
        // The first one is the best one. A picture can be larger than what this phone has room for.
        for (i in 0 until formats.length()) {
            val name = formats.getJSONArray(i).getString(0)
            val size = formats.getJSONArray(i).getInt(1)
            if (name == SECRET || name == "CanIncludeInClipboardHistory") secret = true
            if (kind.isEmpty() && name in listOf("text", "PNG", "picture") && size <= Runtime.getRuntime().maxMemory() / 4) {
                kind = name
                data = ByteArray(size).also(input::readFully)
            } else input.skip(size)
        }
        if (!here) return false
        if (kind.isEmpty()) return true
        synchronized(board) {
            val before = seen
            seen = question.getString("copy")
            try {
                val clip = if (kind == "text") ClipData.newPlainText("ChubbyLight", String(data, Charsets.UTF_16LE).substringBefore('\u0000').replace("\r\n", "\n"))
                    else ClipData.newUri(app.contentResolver, "ChubbyLight", keep(if (kind == "PNG") data else bmp(data)))
                clip.description.extras = PersistableBundle().apply {
                    putString(MARK, seen)
                    putBoolean(ClipDescription.EXTRA_IS_SENSITIVE, secret)
                }
                board.setPrimaryClip(clip)
            } catch (error: Throwable) { seen = before }  // No picture after all, or too long a text for Android.
        }
        return true
    }

    /** Other apps get a picture as a file. Only the last one is kept. */
    private fun keep(picture: ByteArray): Uri {
        val decoded = decode(ImageDecoder.createSource(ByteBuffer.wrap(picture)))
        val folder = File(app.cacheDir, "copies").apply { deleteRecursively(); mkdirs() }
        val file = File(folder, "${System.currentTimeMillis()}.png")
        file.outputStream().use { decoded.compress(Bitmap.CompressFormat.PNG, 100, it) }
        return FileProvider.getUriForFile(app, "${app.packageName}.copies", file)
    }

    private fun decode(source: ImageDecoder.Source, opaque: Boolean = false) = ImageDecoder.decodeBitmap(source) { decoder, about, _ ->
        decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
        if (opaque) decoder.setPostProcessor { it.drawColor(Color.WHITE, BlendMode.DST_OVER); PixelFormat.OPAQUE }
        val scale = sqrt(LARGEST / about.size.width / about.size.height)
        if (scale < 1) decoder.setTargetSize((about.size.width * scale).toInt(), (about.size.height * scale).toInt())
    }

    /** A picture as Windows wants it: 40 bytes about it and then the pixels, the last row first. */
    private fun dib(uri: Uri): ByteArray {
        val picture = decode(ImageDecoder.createSource(app.contentResolver, uri), opaque = true)
        val (width, height) = picture.width to picture.height
        val all = ByteBuffer.allocate(40 + width * height * 4).order(ByteOrder.LITTLE_ENDIAN)
        all.putInt(40).putInt(width).putInt(height).putShort(1).putShort(32).position(40)
        val row = IntArray(width)
        for (y in height - 1 downTo 0) {
            picture.getPixels(row, 0, width, 0, y, width, 1)
            for (pixel in row) all.putInt(pixel)
        }
        return all.array()
    }

    /** The other way round. It is a BMP file whose beginning is missing: where the pixels are. */
    private fun bmp(dib: ByteArray): ByteArray {
        val about = ByteBuffer.wrap(dib).order(ByteOrder.LITTLE_ENDIAN)
        val (size, bits, kind, colors) = listOf(about.getInt(0), about.getShort(14).toInt(), about.getInt(16), about.getInt(32))
        val start = 14 + size + (if (size == 40 && kind == 3) 12 else 0) + 4 * (if (colors == 0 && bits <= 8) 1 shl bits else colors)
        return ByteBuffer.allocate(14).order(ByteOrder.LITTLE_ENDIAN).put("BM".toByteArray()).putInt(14 + dib.size).putInt(0).putInt(start).array() + dib
    }

    private companion object {
        /** What was seen last, by PC. */
        val last = ConcurrentHashMap<String, String>()
        const val MARK = "ChubbyLight.Copy"
        /** Keeps it out of the clipboard history of Windows. */
        const val SECRET = "ExcludeClipboardContentFromMonitorProcessing"
        const val LARGEST = 12_600_000.0  // Pixels, as many as most cameras of phones take.
    }
}

private fun DataInputStream.skip(size: Int) {
    val part = ByteArray(65536)
    var left = size
    while (left > 0) left -= read(part, 0, minOf(left, part.size)).also { if (it < 0) throw EOFException() }
}
