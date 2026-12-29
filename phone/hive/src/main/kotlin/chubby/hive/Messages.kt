package chubby.hive

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.util.AtomicFile
import chubby.hive.Message.Trouble
import java.io.DataInputStream
import java.io.File
import java.io.FileNotFoundException
import java.io.IOException
import java.io.OutputStream
import java.net.Socket
import java.util.UUID
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.CopyOnWriteArraySet
import kotlin.concurrent.thread
import org.json.JSONArray
import org.json.JSONObject

/**
 * One from this phone waits until the PC has it. It is a text or the name of a file, and [file] is where that lies on this phone, or empty for a whole folder in Downloads. [trouble]
 * says why it doesn't arrive.
 */
data class Message(
    val id: String, val mine: Boolean, val time: Long, val text: String, val open: Boolean,
    val file: String? = null, val trouble: Trouble? = null,
    val read: Boolean = false, val receipts: Boolean = false, val pendingRead: Boolean = false,
    val batch: String? = null,
) {
    enum class Trouble { REFUSED, GONE, FAILED }
    /** What still has to happen: the PC doesn't have it yet, or nobody has read it here. */
    val waits get() = mine && open
    val new get() = !mine && open
}

/**
 * Short messages with the PCs of the Hive, see features/messenger/Messenger.cpp. Nobody can call a phone. So as long as the app is open it stays in touch with every PC that is on,
 * and fetches what waits there. [door] leads to the feature on a PC.
 */
class Messages(private val app: Context, folder: File, private val door: (Computer) -> Socket?) {
    private val file = AtomicFile(File(folder, "messages.json"))
    private val inboxes = HashMap<String, Inbox>()
    private val busy = HashSet<String>()
    private val files = Files(app)
    private val receiving = ConcurrentHashMap<String, Any>()
    private val tries = ConcurrentHashMap<String, Int>()

    /** By PC, the newest last. */
    @Volatile var all = emptyMap<String, List<Message>>()
        private set
    /** Told about every change, on any thread. */
    val listeners = CopyOnWriteArraySet<() -> Unit>()

    init {
        runCatching { JSONObject(String(file.readFully())) }.getOrNull()?.let { before ->
            all = before.keys().asSequence().associateWith { pc ->
                before.getJSONArray(pc).run { List(length(), ::getJSONObject) }.map {
                    Message(it.getString("id"), it.getBoolean("mine"), it.getLong("time"), it.getString("text"), it.getBoolean("open"),
                        it.word("file"), it.word("trouble")?.let(Trouble::valueOf), it.optBoolean("read"), it.optBoolean("receipts"), it.optBoolean("pendingRead"), it.word("batch"))
                }
            }
        }
    }

    fun with(pc: String) = all[pc].orEmpty()

    fun write(pc: Computer, text: String, seen: Set<String> = emptySet()): Boolean {
        // PCs take 4000 bytes.
        if (text.isBlank() || text.toByteArray().size > 4000) return false
        if (!change(pc.id) { markRead(it, seen) + new(text.trim()) }) return false
        deliver(pc)
        return true
    }

    /** Files that the user has picked. They land on the desktop of the PC. */
    fun write(pc: Computer, some: List<Uri>): Boolean {
        val batch = if (some.size > 1) UUID.randomUUID().toString().uppercase() else null
        val chosen = some.map { file ->
            // It may have to wait for the PC, also until after a restart.
            runCatching { app.contentResolver.takePersistableUriPermission(file, Intent.FLAG_GRANT_READ_URI_PERMISSION) }
            new(files.name(file)).copy(file = file.toString(), batch = batch)
        }
        if (!change(pc.id) { it + chosen }) return false
        deliver(pc)
        return true
    }

    private fun new(text: String) = Message(UUID.randomUUID().toString().uppercase(), true, System.currentTimeMillis(), text, true)

    fun read(pc: String, ids: Collection<String> = with(pc).filter { it.new }.map { it.id }) {
        val seen = ids.toSet()
        if (seen.isEmpty()) return
        change(pc) { markRead(it, seen) }
    }

    private fun markRead(messages: List<Message>, seen: Set<String>) =
        if (seen.isEmpty()) messages else messages.map { if (it.new && it.id in seen) it.copy(open = false, pendingRead = it.receipts) else it }

    /** These PCs are on. Without any, the phone is out of touch. */
    fun touch(pcs: List<Computer>) {
        synchronized(inboxes) {
            inboxes.values.removeAll { old -> pcs.none { it.id == old.pc.id && it.address == old.pc.address && it.port == old.pc.port }.also { if (it) old.end() } }
            for (pc in pcs) inboxes.getOrPut(pc.id) { Inbox(pc) }
        }
        for (pc in pcs) if (with(pc.id).any { it.waits }) deliver(pc)
    }

    /** The phone has left its Hive. */
    fun forget() {
        touch(emptyList())
        synchronized(this) {
            val old = all
            all = emptyMap()
            file.delete()
            old.values.forEach { discardNotes(it) }
        }
        listeners.forEach { it() }
    }

    // Only recordings created by this app are owned by the conversation.
    private fun discardNotes(removed: List<Message>) {
        for (message in removed) {
            val source = message.file ?: continue
            if (!message.mine || !source.startsWith("content://${app.packageName}.copies/notes/")) continue
            val parts = Uri.parse(source).pathSegments
            if (parts.size != 3 || parts[2] != "Voice note.m4a" || !parts[1].uppercase().matches(MessageId)) continue
            val dir = File(app.filesDir, "notes/${parts[1]}")
            File(dir, "Voice note.m4a").delete()
            dir.delete()
        }
    }

    private fun change(pc: String, edit: (List<Message>) -> List<Message>): Boolean {
        synchronized(this) {
            val before = with(pc)
            val edited = edit(before)
            // Keep pending sends and receipts until acknowledged, in addition to the last 200.
            var spare = edited.count { !it.waits && !it.pendingRead } - 200
            val after = edited.filter { it.waits || it.pendingRead || spare-- <= 0 }
            if (after == before) return true
            val next = all + (pc to after)
            val text = JSONObject(next.mapValues { (_, some) -> JSONArray(some.map { JSONObject(mapOf(
                "id" to it.id, "mine" to it.mine, "time" to it.time, "text" to it.text, "open" to it.open,
                "file" to it.file, "batch" to it.batch, "trouble" to it.trouble?.name, "read" to it.read, "receipts" to it.receipts, "pendingRead" to it.pendingRead,
            )) }) })
            val output = try { file.startWrite() } catch (_: IOException) { return false }
            try {
                output.write(text.toString().toByteArray())
                file.finishWrite(output)
            } catch (_: IOException) {
                file.failWrite(output)
                return false
            }
            all = next
            if (after.size < edited.size) discardNotes(edited.filter { it !in after })
        }
        listeners.forEach { it() }
        return true
    }

    /** Brings over what waits, in order. If that doesn't work, [touch] tries again. */
    private fun deliver(pc: Computer) {
        synchronized(busy) { if (!busy.add(pc.id)) return }
        thread {
            try {
                val open = door(pc)
                change(pc.id) { some -> some.map { if (it.waits) it.copy(trouble = if (open == null) Trouble.REFUSED else null) else it } }
                open?.use { line ->
                    // A PC may first have to move a large file to another drive.
                    line.soTimeout = 300_000
                    val answers = DataInputStream(line.getInputStream().buffered())
                    while (true) {
                        val next = with(pc.id).firstOrNull { it.waits } ?: break
                        val trouble = if (next.file != null) send(next, line.getOutputStream(), answers) else {
                            line.getOutputStream().say("id" to next.id, "time" to next.time, "text" to next.text, "receipts" to "poll")
                            val reply = answers.words()
                            if (reply.optBoolean("blocked")) Trouble.REFUSED else if (reply.getBoolean("ok")) null else break
                        }
                        if (!change(pc.id) { some -> some.map { if (it.id == next.id) it.copy(open = false, trouble = trouble) else it } }) break
                        if (next.file != null && all.values.flatten().none { it.waits && it.file == next.file })
                            runCatching { app.contentResolver.releasePersistableUriPermission(Uri.parse(next.file), Intent.FLAG_GRANT_READ_URI_PERMISSION) }
                    }
                }
            } catch (error: Throwable) { /* It waits for the next time. */ } finally { synchronized(busy) { busy.remove(pc.id) } }
        }
    }

    /** Sends the file of this message, and says what is left to say about it. */
    private fun send(next: Message, line: OutputStream, answers: DataInputStream): Trouble? {
        if (tries.merge(next.id, 1, Int::plus)!! > 10) return Trouble.FAILED
        val uri = Uri.parse(next.file)
        val source = try { app.contentResolver.openAssetFileDescriptor(uri, "r")!! } catch (error: FileNotFoundException) { return Trouble.GONE } catch (error: SecurityException) { return Trouble.GONE }
        source.use {
            line.say("id" to next.id, "time" to next.time, "file" to next.text, "receipts" to "poll", "batch" to next.batch.orEmpty())
            // It may be there already, and only the answer got lost.
            val reply = answers.words()
            if (reply.optBoolean("blocked")) return Trouble.REFUSED
            return if (!reply.getBoolean("ready") || files.send(it, next.text, files.made(uri) ?: next.time, line, answers)) null else Trouble.FAILED
        }
    }

    private inner class Inbox(val pc: Computer) : Conversation({ door(pc) }) {
        init { begin() }

        override fun converse(line: Socket) {
            val input = DataInputStream(line.getInputStream().buffered())
            var last = ""
            var readAck = emptySet<String>()
            // The PC answers when there is one, or after 20 seconds.
            line.soTimeout = 30_000
            while (!over) {
                Thread.sleep(50)  // Nobody writes faster than that.
                val pending = with(pc.id).asSequence().filter { it.pendingRead }.take(ReceiptBatch).map { it.id }.toSet()
                line.getOutputStream().say("fetch" to last, "receipts" to "poll", "read" to JSONArray(pending), "readAck" to JSONArray(readAck))
                val words = input.words()
                val received = words.receiptIds("read")
                val acknowledged = words.receiptIds("readAck").intersect(pending)
                if (received.isNotEmpty() || acknowledged.isNotEmpty()) {
                    val saved = change(pc.id) { some -> some.map {
                        when {
                            it.mine && it.id in received -> it.copy(read = true)
                            it.pendingRead && it.id in acknowledged -> it.copy(pendingRead = false)
                            else -> it
                        }
                    } }
                    if (!saved) throw IOException("Read receipts could not be saved")
                }
                readAck = received
                last = words.optString("id")
                if (last.isEmpty()) continue
                if (!last.matches(MessageId)) throw IOException("This is no message")
                val receipts = words.optString("receipts") == "push"
                val time = minOf(words.getLong("time"), System.currentTimeMillis())
                if (words.has("file")) {
                    line.soTimeout = 300_000  // The PC may have to fetch it from a cloud itself.
                    val batch = words.optString("batch").takeIf { it.matches(MessageId) }
                    file(last, time, words.getString("file"), receipts, batch, input, line.getOutputStream())
                    line.soTimeout = 30_000
                    last = ""  // That was the answer already.
                } else add(Message(last, false, time, words.getString("text").take(4000), true, receipts = receipts))
            }
        }

        /** The PC may not have heard that it is here already. */
        private fun add(new: Message) {
            if (!change(pc.id) { some -> if (some.any { it.id == new.id }) some else some + new }) throw IOException("Message could not be saved")
        }

        // An earlier line to this PC may still be busy with the same one.
        private fun file(id: String, time: Long, name: String, receipts: Boolean, batch: String?, input: DataInputStream, output: OutputStream) = synchronized(receiving.getOrPut(pc.id) { Any() }) {
            val new = with(pc.id).none { it.id == id }
            output.say("ready" to new)
            if (new) {
                val there = files.receive(id, name, input, output)
                if (there != null) add(Message(id, false, time, name, true, there, receipts = receipts, batch = batch))
                output.say("ok" to (there != null))
            }
        }
    }
}

private const val ReceiptBatch = 64
private val MessageId = Regex("[0-9A-F-]{36}")

private fun JSONObject.receiptIds(name: String): Set<String> {
    if (!has(name)) return emptySet()
    val list = getJSONArray(name)
    if (list.length() > ReceiptBatch) throw IOException("Too many read receipts")
    return List(list.length()) { list.getString(it) }.toSet().also { ids ->
        if (ids.any { !it.matches(MessageId) }) throw IOException("Invalid read receipt ID")
    }
}

private fun JSONObject.word(name: String) = if (isNull(name)) null else getString(name)
