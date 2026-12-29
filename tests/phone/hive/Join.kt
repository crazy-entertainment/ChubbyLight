package chubby.hive

import android.app.Activity
import android.app.Instrumentation
import android.content.ContentUris
import android.net.Uri
import android.os.Bundle
import android.provider.MediaStore
import android.util.Log
import androidx.core.content.FileProvider
import java.io.DataInputStream
import java.io.File
import java.io.IOException
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.util.Base64
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import org.json.JSONArray
import org.json.JSONObject

/** A phone joins the Hive of a running PC with its code and meets it, inside of a real app, because only apps get a key store. See tests/Test-Phone.ps1. */
class Join : Instrumentation() {
    private val report = StringBuilder()
    private lateinit var given: Bundle

    override fun onCreate(arguments: Bundle) {
        given = arguments
        start()
    }

    override fun onStart() {
        val outcome = runCatching { screens(); microphone(); messages(); join(String(Base64.getUrlDecoder().decode(given.getString("code")))) }
        report.append(outcome.exceptionOrNull()?.let(Log::getStackTraceString) ?: "DONE").append('\n')
        finish(if (outcome.isSuccess) Activity.RESULT_OK else Activity.RESULT_CANCELED, Bundle().apply { putString("stream", report.toString()) })
    }

    private fun check(good: Boolean, what: String) {
        if (!good) throw AssertionError("Failed: $what")
        report.append("PASS $what\n")
    }

    private fun refused(attempt: () -> Unit) = runCatching(attempt).exceptionOrNull()
    private fun reason(attempt: () -> Unit) = try { attempt(); null } catch (error: Refused) { error.reason }

    /** The same record with another first character in this field. */
    private fun changed(record: ByteArray, field: String): ByteArray {
        val text = String(record)
        val at = text.indexOf("\"$field\":\"") + field.length + 4
        if (at < field.length + 4) throw AssertionError("Nothing to change: $field")
        return text.replaceRange(at, at + 1, if (text[at] == 'A') "B" else "A").toByteArray()
    }

    private fun screens() {
        check(listOf("100.64.0.1", "100.127.255.254").all(::tailscale) && listOf("100.63.0.1", "100.128.0.1", "192.168.1.2", "home.example", "fd7a::1", "").none(::tailscale), "only Tailscale's addresses count outside of the house")
        // Two rows of two, from the bottom: red and green, blue and white.
        fun of(width: Int, vararg bytes: Int) = JSONObject(mapOf("w" to width, "h" to 2, "pixels" to Base64.getEncoder().encodeToString(ByteArray(bytes.size) { bytes[it].toByte() })))
        val picture = screen(of(2, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255))
        val colors = List(4) { picture.getPixel(it % 2, it / 2) and 0xffffff }
        check(colors == listOf(0x0000ff, 0xffffff, 0xff0000, 0x00ff00), "the small picture of a PC is the right way up and has its colors")
        check(refused { screen(of(3, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255)) } != null, "and one that isn't complete is none")
        val normal = of(20, *IntArray(120))
        check(screen(normal).width == 20 && refused { screen(normal, blurred = true) } != null, "a full preview cannot replace a blurred one")
    }

    /** The test plays the PC. */
    private fun microphone() = ServerSocket(0, 9, InetAddress.getLoopbackAddress()).use { pc ->
        pc.soTimeout = 5000
        val microphone = Microphone({ Socket(pc.inetAddress, pc.localPort) }) { }
        fun meet() = pc.accept().apply { soTimeout = 5000 }
        fun DataInputStream.record() = JSONObject(readLine())
        meet().use {
            val said = DataInputStream(it.inputStream)
            check(said.record().getBoolean("microphone"), "it offers its microphone")
            it.outputStream.write("{\"listening\":false}\n".toByteArray())
            Thread.sleep(700)
            check(said.available() == 0, "and keeps it off while nobody listens")
            it.outputStream.write("{\"listening\":true}\n".toByteArray())
            var begun = 0L
            for (piece in 0..100) {
                said.readFully(ByteArray(said.record().getInt("voice").also { size -> if (size != 960) throw AssertionError("$size bytes") }))
                if (piece == 0) begun = System.nanoTime()
            }
            val second = (System.nanoTime() - begun) / 1_000_000
            check(second in 800..1200, "then a second of its voice arrives in one second ($second ms)")
            it.outputStream.write("{\"listening\":false}\n".toByteArray())
            Thread.sleep(500)
            said.skipBytes(said.available())
            Thread.sleep(500)
            check(said.available() == 0, "and it stops with whoever listened")
        }
        meet().use { it.outputStream.write("nonsense\n".toByteArray()) }
        meet().use {
            val said = DataInputStream(it.inputStream)
            check(said.record().getBoolean("microphone"), "after a broken connection or nonsense it comes back")
            microphone.end()
            check(said.read() < 0, "and leaves when it is switched off")
        }
        val told = CountDownLatch(1)
        Microphone({ null }) { told.countDown() }
        check(told.await(5, TimeUnit.SECONDS), "it says so when the PC wants none")
    }

    /** One that other apps could have, and how they name it. */
    private fun file(name: String, content: ByteArray) = File(targetContext.cacheDir, "copies/$name").apply { parentFile!!.mkdirs(); writeBytes(content) }
        .let { it to FileProvider.getUriForFile(targetContext, "${targetContext.packageName}.copies", it) }

    /** The test plays the PC. */
    private fun messages() = ServerSocket(0, 9, InetAddress.getLoopbackAddress()).use { house ->
        house.soTimeout = 5000
        val pc = Computer("A".repeat(64), "Test", "", 0, true)
        fun begin() = Messages(targetContext, targetContext.cacheDir) { Socket(house.inetAddress, house.localPort) }
        class Line(val socket: Socket = house.accept().apply { soTimeout = 5000 }) {
            private val input = DataInputStream(socket.inputStream)
            fun hear() = input.words()
            fun give(bytes: ByteArray) = socket.outputStream.write(bytes)
            fun bytes(count: Int) = ByteArray(count).also(input::readFully)
            fun say(vararg words: Pair<String, Any>) = socket.outputStream.write("${JSONObject(mapOf(*words))}\n".toByteArray())
            val gone get() = try { input.read() < 0 } catch (_: java.net.SocketException) { true }
        }
        fun soon(what: String, ready: () -> Boolean) {
            for (i in 0 until 100) if (ready()) return check(true, what) else Thread.sleep(50)
            check(false, what)
        }
        val blocked = File.createTempFile("messages", ".tmp", targetContext.cacheDir)
        try {
            val unavailable = Messages(targetContext, blocked) { error("unsaved message sent") }
            check(!unavailable.write(pc, "draft") && unavailable.all.isEmpty(), "the caller can keep an unsaved draft")
        } finally {
            blocked.delete()
        }
        begin().forget()
        val messages = begin()
        val text = "Grüße 📱 \"now\"\nand here"
        messages.write(pc, " $text ")
        messages.write(pc, " ")
        messages.write(pc, "ü".repeat(2001))
        val lost = Line()
        val first = lost.hear()
        lost.socket.close()
        check(first.getString("text") == text && first.getString("id").matches(Regex("[0-9A-F-]{36}")) && messages.with(pc.id).single().waits, "a message goes to the PC as it was written, and waits if that breaks")
        messages.write(pc, "second")
        messages.touch(listOf(pc))
        // One line brings, the other one fetches.
        var words = listOf<Pair<Line, JSONObject>>()
        while (words.none { it.second.has("fetch") } || words.none { it.second.has("text") }) words += Line().let { it to it.hear() }
        val (bringing, again) = words.last { it.second.has("text") }
        bringing.say("ok" to true)
        check(again.getString("id") == first.getString("id") && bringing.hear().getString("text") == "second", "then it goes again, and what was written later comes after it")
        bringing.say("ok" to true)
        soon("the PC has both") { messages.with(pc.id).run { size == 2 && none { it.waits } } }

        val (inbox, question) = words.first { it.second.has("fetch") }
        val id = "0123456789".repeat(4).take(36)
        inbox.say("id" to id, "time" to 5, "text" to text)
        check(question.getString("fetch") == "" && inbox.hear().getString("fetch") == id, "it fetches what waits on the PC, and says that it is here")
        inbox.say()
        check(inbox.hear().getString("fetch") == "", "and asks again when there was nothing")
        inbox.socket.outputStream.write("nonsense\n".toByteArray())
        var next = Line()
        next.hear()
        next.say("id" to id, "time" to 5, "text" to text)
        check(next.hear().getString("fetch") == id && messages.with(pc.id).run { size == 3 && last().new && last().text == text }, "it comes back after nonsense, and takes nothing twice")
        check(begin().all == messages.all, "everything is still there after a restart")
        messages.read(pc.id)
        check(messages.with(pc.id).none { it.new }, "until someone reads it")
        val readId = "0123456789".repeat(4).takeLast(36)
        next.say("id" to readId, "time" to 5, "text" to "new peer", "receipts" to "push")
        next.hear()
        messages.read(pc.id, listOf(readId))
        next.say()
        check(next.hear().getJSONArray("read").getString(0) == readId && begin().with(pc.id).last().pendingRead,
            "a marked read receipt stays on disk and goes with the next fetch")
        next.socket.close()
        next = Line()
        check(next.hear().getJSONArray("read").getString(0) == readId, "a receipt is retried after the connection breaks")
        val outgoing = first.getString("id")
        next.say("readAck" to JSONArray(listOf(readId)), "read" to JSONArray(listOf(outgoing, readId)))
        val confirmation = next.hear()
        check(confirmation.getJSONArray("read").length() == 0 && confirmation.getJSONArray("readAck").getString(0) == outgoing &&
            begin().with(pc.id).run { first().read && !last().read && !last().pendingRead }, "receipts and acknowledgements persist without marking an incoming message as remotely read")
        for (i in 1..210) { next.say("id" to "%036d".format(i), "time" to i, "text" to "$i"); next.hear() }
        check(messages.with(pc.id).run { size == 200 && last().text == "210" }, "the last 200 stay")
        val off = Computer(pc.id, "Off")
        Messages(targetContext, targetContext.cacheDir) { throw IOException("off") }.run {
            repeat(210) { write(off, "$it") }
            check(with(pc.id).run { size == 410 && first().text == "11" }, "and whatever waits counts extra, so it never takes the room of something new")
        }
        messages.touch(emptyList())
        check(next.gone, "nobody stays in touch when the app is closed")
        Messages(targetContext, targetContext.cacheDir) { null }.run {
            write(pc, "nobody wants it")
            soon("it says so when the PC takes none") { with(pc.id).last().run { waits && trouble == Message.Trouble.REFUSED } }
        }
        messages.forget()
        check(messages.all.isEmpty() && begin().all.isEmpty(), "and all of it goes with the Hive")

        // The bytes of a file go between the lines.
        val small = file("Urlaub: 1?.txt", "sun".toByteArray())
        val large = file("film.mp4", ByteArray(3_000_000) { (it * 31 + it / 777).toByte() })
        messages.write(pc, "blocked text")
        Line().run {
            check(hear().has("text"), "the phone offers a message")
            say("blocked" to true, "ok" to false)
            check(gone, "a refused message ends the delivery")
        }
        messages.write(pc, listOf(small.second))
        Line().run {
            check(hear().has("file"), "the phone offers a file")
            say("blocked" to true, "ok" to false)
            check(gone, "no file data is sent after a refusal")
        }
        soon("both refusals are final") { messages.with(pc.id).run { size == 2 && all { !it.waits && it.trouble == Message.Trouble.REFUSED } } }
        messages.forget()
        messages.write(pc, listOf(small.second))
        Line().run {
            val offer = hear()
            say("ready" to true)
            val head = hear()
            check(offer.getString("file") == "Urlaub_ 1_.txt" && head.getString("path") == "Urlaub_ 1_.txt" && head.getLong("size") == 3L && String(bytes(3)) == "sun", "a file goes with a name that Windows takes")
            check(kotlin.math.abs(head.getLong("time") / 10_000 - 11_644_473_600_000 - System.currentTimeMillis()) < 60_000 && hear().getBoolean("end"), "and with its time")
            say("files" to 1)
            say("ok" to true)
        }
        soon("then it doesn't wait any more") { messages.with(pc.id).single().run { !waits && trouble == null && file != null } }
        messages.write(pc, listOf(large.second))
        Line().run {
            hear()
            say("ready" to true)
            hear()
            say("from" to 0)
            bytes(1_000_000)
            socket.close()
        }
        Thread.sleep(300)
        val restarted = begin()
        restarted.write(pc, "after it")
        Line().run {
            hear()
            say("ready" to true)
            hear()
            say("skip" to true)  // It still holds what it has of the first try.
            check(hear().getBoolean("end"), "it waits when the PC can't take a file yet")
            say("files" to 0)
            say("ok" to false)
            check(gone && restarted.with(pc.id)[1].waits, "and tries again later")
        }
        restarted.write(pc, "and after that")
        Line().run {
            hear()
            say("ready" to true)
            val head = hear()
            say("from" to 1_000_000)
            check(head.getLong("size") == 3_000_000L && bytes(2_000_000).contentEquals(large.first.readBytes().copyOfRange(1_000_000, 3_000_000)) && hear().getBoolean("end"), "after a break a large file goes on where it stopped, also after a restart")
            say("files" to 1)
            say("ok" to false)
            check(hear().getString("text") == "after it" && restarted.with(pc.id)[1].run { !waits && trouble == Message.Trouble.FAILED }, "one that the PC can't take holds up nothing")
            say("ok" to true)
            hear()
            say("ok" to true)
        }
        large.first.delete()
        restarted.write(pc, listOf(large.second))
        Line()
        soon("neither does one that is gone") { restarted.with(pc.id).last().run { !waits && trouble == Message.Trouble.GONE } }
        restarted.forget()

        // A folder from the PC, with a break in the middle of the larger file.
        val film = ByteArray(3_000_000) { (it * 7 + it / 333).toByte() }
        val folder = "Holiday ${System.nanoTime()}"
        val taking = begin().apply { touch(listOf(pc)) }
        fun Line.offer(id: String, name: String) {
            hear()
            say("id" to id, "time" to 5, "file" to name)
        }
        fun Line.begins() {
            say("path" to folder)
            say("path" to "$folder/Day 1")
            say("path" to "$folder/Day 1/a.txt", "size" to 3, "time" to 7)
            give("sun".toByteArray())
            say("path" to "$folder/film.mp4", "size" to film.size, "time" to 8)
        }
        Line().run {
            offer("F".repeat(36), folder)
            check(hear().getBoolean("ready"), "it takes files from a PC")
            begins()
            check(hear().getLong("from") == 0L, "the whole of a new one")
            give(film.copyOf(1_000_000))
            Thread.sleep(300)
            socket.close()
        }
        Line().run {
            offer("F".repeat(36), folder)
            hear()
            begins()
            val from = hear().getInt("from")
            check(from == 1_000_000 && taking.with(pc.id).isEmpty(), "and after a break only the rest, and nobody sees half of it")
            give(film.copyOfRange(from, film.size))
            say("skipped" to "$folder/locked", "reason" to "in use")
            say("end" to true)
            check(hear().run { getInt("files") == 2 && getJSONArray("skipped").length() == 1 } && hear().getBoolean("ok"), "then it says what arrived")
            offer("F".repeat(36), folder)
            check(!hear().getBoolean("ready"), "and takes nothing twice")
            offer("C".repeat(36), "locked.txt")
            hear()
            say("skipped" to "locked.txt", "reason" to "in use")
            say("end" to true)
            hear()
            check(!hear().getBoolean("ok") && taking.with(pc.id).size == 1, "nothing isn't something")
            offer("E".repeat(36), "note.txt")
            hear()
            say("path" to "note.txt", "size" to 3, "time" to 7)
            give("one".toByteArray())
            say("end" to true)
            hear()
            hear()
        }
        // The same folder again, while the app has gone and come back in the middle of it.
        taking.touch(emptyList())
        taking.touch(listOf(pc))
        val old = Line()
        old.offer("B".repeat(36), folder)
        old.hear()
        old.say("path" to "$folder/b.txt", "size" to 3, "time" to 7)
        taking.touch(emptyList())
        old.give("two".toByteArray())
        old.say("end" to true)
        taking.touch(listOf(pc))
        Line().run {
            offer("B".repeat(36), folder)
            if (hear().getBoolean("ready")) {
                say("path" to "$folder/b.txt", "size" to 3, "time" to 7)
                give("two".toByteArray())
                say("end" to true)
                hear()
                hear()
            }
        }
        soon("a message never comes twice") { taking.with(pc.id).run { size == 3 && map { it.id }.toSet().size == 3 } }
        val downloads = targetContext.contentResolver
        fun read(uri: Uri) = downloads.openInputStream(uri)!!.use { it.readBytes() }
        val mine = downloads.query(MediaStore.Downloads.EXTERNAL_CONTENT_URI, arrayOf("_id", "relative_path", "_display_name"), null, null, null)!!.use {
            generateSequence { if (it.moveToNext()) it.getString(1) + it.getString(2) to ContentUris.withAppendedId(MediaStore.Downloads.EXTERNAL_CONTENT_URI, it.getLong(0)) else null }.toMap()
        }
        check(String(read(mine["Download/$folder/Day 1/a.txt"]!!)) == "sun" && read(mine["Download/$folder/film.mp4"]!!).contentEquals(film), "a folder lies in Downloads as it was")
        check(String(read(mine["Download/$folder (2)/b.txt"]!!)) == "two" && mine.keys.none { it.startsWith("Download/$folder (3)") }, "and never gets mixed with another one")
        check(taking.with(pc.id).run { first().file == "" && String(read(Uri.parse(get(1).file))) == "one" }, "a file can be opened from the message")
        for (path in listOf("../up.txt", "$folder/../../up.txt", "other.txt", "$folder/\u202Egpj.exe")) Line().run {
            offer("D".repeat(36), folder)
            hear()
            say("path" to path, "size" to 3, "time" to 7)
            check(gone, "nothing leads out of there: $path")
        }
        Line().run {
            offer("D".repeat(36), folder)
            hear()
            say("path" to "$folder/less.txt", "size" to -5, "time" to 7)
            check(gone, "no file is smaller than nothing")
        }
        Line().run {
            offer("D".repeat(36), folder)
            hear()
            say("path" to "$folder/huge.bin", "size" to Long.MAX_VALUE, "time" to 7)
            check(hear().optBoolean("skip"), "what can never fit is not even started")
            say("end" to true)
            check(hear().getInt("files") == 0 && !hear().getBoolean("ok"), "and leaves nothing behind")
        }
        listOf(mine.getValue("Download/$folder/Day 1/a.txt"), mine.getValue("Download/$folder/film.mp4"),
            mine.getValue("Download/$folder (2)/b.txt"), Uri.parse(taking.with(pc.id)[1].file)
        ).forEach { downloads.delete(it, null, null) }
        taking.forget()
        check(Files.usable("a".repeat(200) + ".jpg").run { length == 150 && endsWith("a.jpg") } && Files.usable("CON.txt") == "_CON.txt" && Files.usable("x. ") == "x" && Files.usable("") == "_", "every name becomes one for Windows, and keeps its ending")
    }

    private fun join(text: String) {
        val folder = targetContext.cacheDir
        val key = "chubby-test"
        fun phone() = Phone(folder, "Test 📱", key)
        phone().leave()

        val code = Code.read(text)!!
        val old = Code.read(text.replace(Regex(":[0-9]{8}:"), ":%08d:".format((code.pin.toInt() + 1) % 100_000_000)))!!
        check(Code.read("https://example.com/") == null && Code.read("$text more") == null && code.addresses.size == 2, "it reads the code of a PC and nothing else")
        val phone = phone()
        check(!phone.joined && reason { phone.join(old) { _, _ -> null } } == Refused.Reason.WRONG, "a wrong PIN gets nothing")

        // This Hive wants a password as well. The dead address in the code comes first.
        val asked = mutableListOf<Pair<String, Boolean>>()
        phone.join(code) { challenge, wrong -> asked += challenge to wrong; if (asked.size == 1) "wrong" else "secret" }
        check(phone.joined && asked == listOf("password" to false, "password" to true), "it joins with the code and the password of the Hive")
        val pc = phone.computers.single()
        check(pc.id == code.pc && pc.online && pc.name.isNotEmpty(), "it knows the PC")
        check(pc.hosts == (given.getString("stream") != null), "it knows whether the PC shares its screen")
        check(reason { phone.join(code) { _, _ -> null } } == Refused.Reason.EXPIRED, "the code works once")

        val again = phone()
        check(again.joined && again.computers == listOf(pc.copy(online = false, shows = false, monitors = emptyList(), remote = false, changing = false, blurred = false, sharing = false)), "after a restart it is still a member without stale displays")
        check(refused { again.door(pc, "Messenger") } is IOException && reason { again.look(pc) } == Refused.Reason.DENIED,
            "cached addresses do not authorize file transfers or previews before sync")
        val start = System.nanoTime()
        again.lookAround()
        check(again.computers == listOf(pc), "it finds the PC again (${(System.nanoTime() - start) / 1_000_000} ms)")
        check(reason { again.look(pc.copy(shows = true, blurred = !pc.blurred)) } == Refused.Reason.DENIED,
            "a preview request with outdated privacy settings is rejected")

        // A stream belongs to whoever has the certificate. Moonlight's part of it isn't tested here.
        if (given.getString("stream") != null) {
            val previous = again.door(pc, "Messenger")!!
            // Simulate waking from sleep without keeping the Windows test waiting.
            @Suppress("UNCHECKED_CAST")
            val met = Phone::class.java.getDeclaredField("met").apply { isAccessible = true }.get(again) as MutableMap<String, Long>
            met[pc.id] = android.os.SystemClock.elapsedRealtime() - 16_000
            check(refused { again.door(pc, "Messenger") } is IOException && reason { again.look(pc) } == Refused.Reason.DENIED,
                "old sync expires for both features and previews")
            again.lookAround()
            check(previous.isClosed && again.computers.single().online, "new sync closes the stale connection before sharing resumes")
            val mine = digest("a certificate".toByteArray())
            check(reason { again.open(pc, mine) { _, _ -> null } } == Refused.Reason.DENIED && !again.stay(pc, mine), "nothing is left of a stream that was cancelled while the PC got ready")
            check(runCatching { again.open(pc, mine, "unknown") { _, _ -> "" } }.exceptionOrNull() is IllegalArgumentException, "an unknown screen is never substituted")
            val virtual = VirtualDisplay(1920, 1080, 60)
            check(runCatching { again.open(pc.copy(remote = false), mine, virtual = virtual) { _, _ -> "" } }.exceptionOrNull() is IllegalArgumentException,
                "a virtual display requires the host to offer one")
            check(runCatching { again.open(pc.copy(remote = true), mine, pc.monitors.first().id, virtual) { _, _ -> "" } }.exceptionOrNull() is IllegalArgumentException,
                "a phone can ask for only one screen")
            if (!pc.remote) check(reason { again.open(pc.copy(remote = true), mine, virtual = virtual) { _, _ -> "" } } == Refused.Reason.VIRTUAL &&
                !again.stay(pc, mine), "if the host loses the feature, a virtual request never falls back to a physical screen")
            val picture = again.open(pc, mine, pc.monitors.first().id) { _, _ -> "" }
            check(picture.certificate.startsWith("-----BEGIN CERTIFICATE-----") && picture.port in 48000..48989 && again.stay(pc, mine), "the PC gets its picture ready for the phone")
            check(!again.stay(pc, digest("another".toByteArray())), "for this one stream only")
            if (pc.monitors.size > 1) {
                again.lookAround()
                val live = again.computers.single()
                check(live.sharing && live.monitors == pc.monitors, "the first stream leaves every monitor available")
                val second = digest("second certificate".toByteArray())
                val other = again.open(live, second, live.monitors[1].id) { _, _ -> "" }
                check(other.port != picture.port && again.stay(live, second) && again.stay(live, mine), "two different monitors stream independently")
                again.close(live, second)
                check(again.stay(live, mine), "closing a second screen leaves the first connected")
            }
            val orders = again.door(pc, "Microphone")!!.apply { soTimeout = 5000 }
            check(!JSONObject(orders.getInputStream().bufferedReader().readLine()).getBoolean("listening") && again.door(pc, "Nothing") == null, "the feature of the PC takes its microphone")
            orders.close()
            val messages = Messages(targetContext, folder) { again.door(it, "Messenger") }
            messages.write(pc, "Hi from the phone 📱")
            fun png(width: Int, height: Int) = java.io.ByteArrayOutputStream().apply {
                android.graphics.Bitmap.createBitmap(width, height, android.graphics.Bitmap.Config.ARGB_8888)
                    .compress(android.graphics.Bitmap.CompressFormat.PNG, 100, this)
            }.toByteArray()
            messages.write(pc, listOf(file("tall.png", png(10, 20)).second, file("wide.png", png(30, 10)).second))
            messages.write(pc, listOf(file("note.txt", "Grüße".toByteArray()).second, file("film.mp4", ByteArray(5_000_000) { (it % 251).toByte() }).second))
            for (i in 0 until 150) { messages.touch(listOf(pc)); if (messages.with(pc.id).run { size == 9 && none { it.waits } }) break; Thread.sleep(100) }
            check(messages.with(pc.id).run { map { it.text }.toSet() == setOf("Hi from the phone 📱", "tall.png", "wide.png", "note.txt", "film.mp4", "And back 🐤", "back.bin") && none { it.waits || it.trouble != null } }, "it writes to the PC, sends files and fetches the answer")
            val photos = messages.with(pc.id).filter { !it.mine && it.text.endsWith(".png") }
            check(photos.map { it.text } == listOf("tall.png", "wide.png") && photos.first().batch != null &&
                photos.first().batch == photos.last().batch, "a photo pair from the PC retains its order and album ID")
            photos.forEach { targetContext.contentResolver.delete(Uri.parse(it.file), null, null) }
            val back = Uri.parse(messages.with(pc.id).single { it.text == "back.bin" }.file)
            check(targetContext.contentResolver.openInputStream(back)!!.use { it.readBytes() }.run { size == 3_000_000 && withIndex().all { (i, one) -> one == (i % 253).toByte() } }, "and a file of the PC")
            targetContext.contentResolver.delete(back, null, null)
            messages.forget()
            again.close(pc, mine)
            check(!again.stay(pc, mine), "and ends it when the phone leaves")
        }

        // The rules of the Hive, below everything the app does.
        val wire = Identity.open(key)
        val hive = JSONObject(String(android.util.AtomicFile(java.io.File(folder, "hive.json")).readFully())).getJSONObject("hive").record()
        val answer = wire.ask(pc.address, pc.port, pc.id, Hive.question(hive, pc.id, "x".toByteArray()))
        check(refused { wire.ask(pc.address, pc.port, wire.id, ByteArray(9)) } != null, "it only talks to the PC it means")
        check(refused { Hive.question(changed(hive, "signature"), pc.id, ByteArray(0)) } is SecurityException &&
              refused { Hive.meet(hive, wire.id, wire.id, changed(answer, "token")) } is SecurityException &&
              refused { Hive.meet(hive, pc.id, wire.id, "{\"ok\":false}".toByteArray()) } is SecurityException, "nothing forged gets into its copy of the Hive")

        if (given.getString("conflict") != null) {
            for (i in 0 until 15) { if (again.conflict) break; again.lookAround() }
            check(again.conflict && phone().conflict && !again.removed && !again.computers.single().online,
                "conflicting rules pause sharing and survive restart")
            check(!again.stay(pc, "0".repeat(64)) && again.door(pc, "Messenger") == null && reason { again.look(pc) } == Refused.Reason.DENIED,
                "conflicting rules stop renewals, messages and previews")
            for (i in 0 until 10) { if (!again.conflict) break; again.lookAround() }
            check(!again.conflict && again.computers.single().online, "sync continues and restores access after the PCs agree")
        }
        // Meanwhile the PC removes it.
        for (i in 0 until 60) { if (again.removed) break; again.lookAround(); Thread.sleep(200) }
        check(again.removed && again.computers.single().online.not(), "it notices when it has been removed")
        check(!again.stay(pc, "0".repeat(64)) && again.door(pc, "Messenger") == null && reason { again.look(pc) } == Refused.Reason.DENIED,
            "a stale PC selection cannot renew, send or preview after removal")
        again.leave()
        check(!again.joined && !phone().joined && Identity.open(key).id != wire.id, "then it can start anew, with another key")
        check(!JSONObject(String(Identity.open(key).ask(pc.address, pc.port, pc.id, Hive.question(hive, pc.id, ByteArray(0))))).getBoolean("ok"), "and a stranger gets nothing")
        phone().leave()
        Identity.forget(key)
    }
}
