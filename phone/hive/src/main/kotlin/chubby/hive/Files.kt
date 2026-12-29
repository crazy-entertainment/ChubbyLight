package chubby.hive

import android.content.ContentValues
import android.content.Context
import android.content.res.AssetFileDescriptor
import android.database.Cursor
import android.net.Uri
import android.provider.DocumentsContract
import android.provider.MediaStore
import android.provider.OpenableColumns
import java.io.DataInputStream
import java.io.EOFException
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import org.json.JSONArray
import org.json.JSONObject

/** Files between this phone and a PC, in the words of features/shared/Files.cpp. Whatever breaks off goes on where it stopped. */
internal class Files(private val app: Context) {
    fun name(file: Uri) = usable(about(file, OpenableColumns.DISPLAY_NAME, Cursor::getString) ?: "")
    fun made(file: Uri) = about(file, DocumentsContract.Document.COLUMN_LAST_MODIFIED, Cursor::getLong)?.takeIf { it > 0 }

    private fun <T> about(file: Uri, what: String, get: Cursor.(Int) -> T): T? = runCatching {
        app.contentResolver.query(file, null, null, null, null)!!.use { it.moveToFirst(); it.get(it.getColumnIndexOrThrow(what)) }
    }.getOrNull()

    /** False if the PC can't take this file. */
    fun send(source: AssetFileDescriptor, name: String, made: Long, line: OutputStream, answers: DataInputStream): Boolean {
        var input: InputStream = source.createInputStream()
        var size = source.length
        if (size < 0) {
            // Nobody knows how much comes from a cloud before all of it is here.
            val copy = File.createTempFile("sending", null, app.cacheDir)
            try {
                copy.outputStream().use(input::copyTo)
                size = copy.length()
                input = copy.inputStream()
            } finally { copy.delete() }  // Whoever has it open can still read it.
        }
        input.use {
            line.say("path" to name, "size" to size, "time" to (made + 11_644_473_600_000) * 10_000)  // Windows counts from 1601, in steps of 100 ns.
            val there = if (size >= LARGE) answers.words() else null
            // After a break the PC may still have its half of the file open for some seconds.
            val later = there?.has("skip") == true
            if (!later) {
                val from = there?.getLong("from") ?: 0
                input.skipFully(from)
                input.pass(size - from, line)
            }
            line.say("end" to true)
            // First what arrived, then whether it is on the desktop.
            if (answers.words().has("error")) throw IOException("The PC can't take it now")
            return answers.words().getBoolean("ok").also { if (later) throw IOException("The PC can't take it yet") }
        }
    }

    /** Takes a file or folder into the downloads of this phone, but nothing half. Says where a file is, "" for a folder, and null if nothing came of it. [id] is the message's. */
    fun receive(id: String, name: String, input: DataInputStream, line: OutputStream): String? {
        val all = File(app.cacheDir, "arriving")
        // What nobody has gone on with for a week.
        all.listFiles()?.filter { System.currentTimeMillis() - it.lastModified() > 7 * 86_400_000L }?.forEach { it.deleteRecursively() }
        val place = File(all, id).apply { mkdirs() }
        val parts = LinkedHashMap<String, File>()
        val skipped = JSONArray()
        var entries = 0
        var staged = 0L
        while (true) {
            val entry = input.words()
            if (entry.has("end")) break
            if (++entries > 20_000) throw IOException("The PC sent too much")
            if (entry.has("skipped")) skipped.put(entry.getString("skipped"))
            if (!entry.has("size")) continue
            val path = entry.getString("path")
            if ((path != name && !path.startsWith("$name/")) || path.split('/').any { it.isEmpty() || it == "." || it == ".." } || TRICKS.containsMatchIn(path)) throw IOException("The PC sent something else")
            val size = entry.getLong("size")
            if (size < 0) throw IOException("The PC sent nonsense")
            // Its name says which version of which file it belongs to.
            val part = File(place, "${digest(path.toByteArray())}.$size-${entry.getLong("time")}")
            if (size < LARGE || part.length() > size) part.delete()
            // All of it is there twice for a moment, and Android needs some room itself.
            if (size > place.usableSpace || 2 * size - part.length() + staged > place.usableSpace - 500 * LARGE) {
                if (size < LARGE) throw IOException("This phone is full")  // It comes without a question.
                line.say("skip" to true)
                skipped.put(path)
                continue
            }
            if (size >= LARGE) line.say("from" to part.length())
            FileOutputStream(part, true).use { input.pass(size - part.length(), it) }
            parts[path] = part
            staged += size
        }
        line.say("files" to parts.size, "bytes" to parts.values.sumOf { it.length() }, "skipped" to skipped)
        val there = ArrayList<Uri>()
        try {
            val folder = if (name in parts) name else free(name)
            for ((path, part) in parts) there += keep(folder + path.removePrefix(name), part)
        } catch (error: Exception) {
            // Android has no room for it, or doesn't like the name. Another try wouldn't change that.
            for (one in there) app.contentResolver.delete(one, null, null)
            there.clear()
        }
        place.deleteRecursively()
        return if (there.isEmpty()) null else if (name in parts) there.single().toString() else ""
    }

    /** Android finds another name for a file that is there already, but would mix two folders. */
    private fun free(folder: String) = generateSequence(1) { it + 1 }.map { if (it == 1) folder else "$folder ($it)" }.first { name ->
        app.contentResolver.query(MediaStore.Downloads.EXTERNAL_CONTENT_URI, null, "relative_path LIKE ?", arrayOf("Download/$name/%"), null)!!.use { it.count == 0 }
    }

    private fun keep(path: String, part: File): Uri {
        val values = ContentValues().apply {
            put(MediaStore.MediaColumns.DISPLAY_NAME, path.substringAfterLast('/'))
            put(MediaStore.MediaColumns.RELATIVE_PATH, "Download/" + path.substringBeforeLast('/', ""))
            put(MediaStore.MediaColumns.IS_PENDING, 1)
        }
        val target = app.contentResolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values) ?: throw IOException("Android gives no place")
        try {
            app.contentResolver.openOutputStream(target)!!.use { output -> part.inputStream().use { it.copyTo(output) } }
            app.contentResolver.update(target, ContentValues().apply { put(MediaStore.MediaColumns.IS_PENDING, 0) }, null, null)
        } catch (error: Exception) {
            app.contentResolver.delete(target, null, null)
            throw error
        }
        return target
    }

    companion object {
        private const val LARGE = 1024 * 1024L  // From here on the other side first says how much it has.
        /** Characters that nobody sees, or that make "exe.jpg" out of "gpj.exe". */
        private val TRICKS = Regex("[\\p{Cntrl}\\u202A-\\u202E\\u2066-\\u2069]")

        /** A name that Windows takes, see files::usable. */
        fun usable(name: String): String {
            val clean = name.replace(TRICKS, "_").replace(Regex("[\\\\/:*?\"<>|]"), "_").trimEnd('.', ' ').let {
                // Windows takes 255 letters, and an unfinished copy needs some of them.
                val ending = it.substringAfterLast('.', "").takeIf { it.length in 1..10 }?.let { ".$it" } ?: ""
                if (it.length <= 150) it else it.take(150 - ending.length).trimEnd { it == '.' || it == ' ' || it.isHighSurrogate() } + ending
            }
            return if (clean.isEmpty() || clean.matches(Regex("(?i)(con|prn|aux|nul|com\\d|lpt\\d)(\\..*)?"))) "_$clean" else clean
        }
    }
}

internal fun OutputStream.say(vararg words: Pair<String, Any>) = write("${JSONObject(mapOf(*words))}\n".toByteArray())

private fun InputStream.skipFully(size: Long) {
    var left = size
    while (left > 0) left -= skip(left).also { if (it <= 0) throw EOFException("The file got shorter") }
}

/** Exactly this many bytes. */
private fun InputStream.pass(size: Long, output: OutputStream) {
    val part = ByteArray(256 * 1024)
    var left = size
    while (left > 0) {
        val count = read(part, 0, minOf(left, part.size.toLong()).toInt())
        if (count < 0) throw EOFException("The file got shorter")
        output.write(part, 0, count)
        left -= count
    }
}
