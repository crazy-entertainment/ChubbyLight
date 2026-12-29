package chubby.hive

import android.graphics.Bitmap
import android.graphics.Color
import android.net.InetAddresses
import android.os.SystemClock
import android.util.AtomicFile
import java.io.DataInputStream
import java.io.File
import java.io.IOException
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.NetworkInterface
import java.net.Socket
import java.net.SocketTimeoutException
import java.nio.ByteBuffer
import java.security.SecureRandom
import java.util.Base64
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.ConcurrentLinkedQueue
import kotlin.concurrent.thread
import org.json.JSONArray
import org.json.JSONObject

/** What the code on the screen of a PC says, see client/Welcome.cpp. */
class Code private constructor(val pc: String, val pin: String, val port: Int, val addresses: List<String>) {
    companion object {
        private val shape = Regex("CHUBBYLIGHT:([0-9A-F]{64}):([0-9]{8}):([0-9]{1,5}):([0-9.:]{7,200})")
        /** Null for the code of something else. */
        fun read(text: String) = shape.matchEntire(text)?.destructured?.let { (pc, pin, port, at) -> Code(pc, pin, port.toInt(), at.split(':')) }
    }
}

/**
 * A PC of the Hive, as this phone last saw it. [address] is where it answers now, either [home] or [outside], which is its address in Tailscale. [shows]: it lets this phone see
 * its screen without a question. [cards]: the numbers of its network cards, which can wake it.
 */
data class Computer(val id: String, val name: String = "", val address: String = "", val port: Int = 0, val online: Boolean = false, val shows: Boolean = false, val outside: String = "",
                    val home: String = address, val cards: List<String> = emptyList(), val monitors: List<Monitor> = emptyList(),
                    val remote: Boolean = false, val changing: Boolean = false, val blurred: Boolean = false, val sharing: Boolean = false,
                    /** Whether it can share its screen at all. A PC can also be there for messages alone. */
                    val hosts: Boolean = true)

data class Monitor(val id: String, val name: String)
data class VirtualDisplay(val width: Int, val height: Int, val fps: Int)

/** Where Moonlight finds the picture of a PC, and the certificate it has to see there. */
class Picture(val address: String, val port: Int, val certificate: String)

class Refused(val reason: Reason) : IOException(reason.name) {
    enum class Reason { EXPIRED, WRONG, DENIED, LIMITED, LATE, LOCKED, BUSY, DARK, LEAVING, VIRTUAL }

    /** What a PC gives as its reason. */
    internal constructor(reply: JSONObject) : this(when {
        reply.optBoolean("limited") -> Reason.LIMITED
        reply.optBoolean("desktopInactive") -> Reason.LOCKED
        reply.optBoolean("layoutBusy") || reply.optBoolean("screensChanging") -> Reason.BUSY
        reply.optBoolean("screenMissing") -> Reason.DARK
        reply.optString("feature") == "Remote" -> Reason.VIRTUAL
        reply.optBoolean("shuttingDown") -> Reason.LEAVING
        else -> Reason.DENIED
    })
}

/**
 * This phone as a member of its Hive: how it gets in, and how it meets the PCs. It has a key of its own and the same copy of the Hive as every PC, but nobody can call it.
 * Everything here waits for the network and belongs on a thread in the background.
 */
class Phone(folder: File, name: String, private val key: String = "ChubbyLight") {
    private val name = name.take(40)  // PCs take 128 bytes.
    private val file = AtomicFile(File(folder, "hive.json"))
    @Volatile private var wire = Identity.open(key)
    @Volatile private var hive: ByteArray? = null
    private var saved = ""
    private val met = ConcurrentHashMap<String, Long>()
    private val channels = mutableMapOf<Socket, String>()

    /** All PCs of the Hive. */
    @Volatile var computers = emptyList<Computer>()
        private set
    val joined get() = hive != null
    /** The name of this phone in the Hive. */
    val id get() = wire.id
    /** The PCs that answer say no. Someone has probably removed this phone. */
    @Volatile var removed = false
        private set
    @Volatile var conflict = false
        private set

    init {
        runCatching { JSONObject(String(file.readFully())) }.getOrNull()?.let { before ->
            hive = before.getJSONObject("hive").record()
            conflict = before.optBoolean("conflict")
            computers = before.getJSONArray("computers").objects().map { Computer(it.getString("id"), it.getString("name"), it.getString("address"), it.getInt("port"), outside = it.optString("outside"), cards = it.optJSONArray("cards").strings(), hosts = it.optBoolean("hosts", true)) }
        }
    }

    /**
     * Gets in with the code on the screen of a PC. The Hive can want more than the code. Then [answer] is asked with "pin" or "password", and whether the last one was wrong,
     * or with "ask" for as long as someone at the PC has to say yes. Null gives up.
     */
    fun join(code: Code, answer: (challenge: String, wrong: Boolean) -> String?) {
        // A PC can be in several networks, and this phone in only one of them.
        var failure: Exception? = null
        val (address, welcome) = code.addresses.filter(::nearby).firstNotNullOfOrNull { at ->
            try { at to ask(at, code.port, code.pc, JSONObject(mapOf("op" to "welcome", "code" to code.pin))) } catch (error: Exception) { null.also { failure = error } }
        } ?: throw IOException("The PC doesn't answer", failure)
        if (!welcome.getBoolean("ok")) throw Refused(if (welcome.optBoolean("wrong")) Refused.Reason.WRONG else Refused.Reason.EXPIRED)
        val invitation = welcome.getJSONObject("invitation").record()
        // Whoever was removed only gets in again as someone new.
        if (removed) leave()
        val question = JSONObject(String(Hive.knock(invitation, code.pc)))
        val last = System.nanoTime() + 120_000_000_000
        while (true) {
            val reply = ask(address, code.port, code.pc, question)
            question.remove("credential")
            if (!reply.getBoolean("ok")) throw Refused(reply)
            if (reply.has("copy")) {
                synchronized(this) {
                    hive = Hive.join(invitation, code.pc, wire.id, reply.record())
                    list(Computer(code.pc, "", address, code.port))
                }
                // From here on it is in. Everything else can also come later.
                runCatching { meet(computers.first { it.id == code.pc }) }
                return
            }
            if (!question.has("nonce")) {
                check(reply.optBoolean("begin"))
                question.put("nonce", ByteArray(32).also(SecureRandom()::nextBytes).joinToString("") { "%02X".format(it) }).put("name", name)
                continue
            }
            val challenge = reply.getString("challenge")
            check(challenge == "ask" || challenge == "pin" || challenge == "password")
            val given = answer(challenge, reply.optBoolean("rejected"))
            if (given == null || System.nanoTime() > last) {
                runCatching { ask(address, code.port, code.pc, question.put("op", "cancelJoin")) }
                throw Refused(if (given == null) Refused.Reason.DENIED else Refused.Reason.LATE)
            }
            if (challenge == "ask") Thread.sleep(500) else question.put("credential", given)
        }
    }

    /** Looks for all PCs, takes over what is new in the Hive, and sees who is there. */
    fun lookAround() {
        if (hive == null) return
        val me = wire
        // On wake, drop expired connections before waiting for discovery or a slow PC.
        synchronized(this) { revoke() }
        val known = computers.filter { it.home.isNotEmpty() }.map { it.copy(address = it.home) } + if (inTailscale()) computers.filter { it.outside.isNotEmpty() }.map { it.copy(address = it.outside) } else emptyList()
        val (reached, no) = meetAll((discover() + known).distinctBy { it.id to it.address })
        // A PC in another network of the house is named by those that see it.
        val told = reached.flatMap { it.second }.filter { other -> reached.none { it.first.id == other.id } }.distinctBy { it.id to it.address }
        val all = (reached + meetAll(told).first).associate { it.first.id to it.first }
        synchronized(this) {
            if (wire !== me) return
            if (all.isNotEmpty() || no) removed = !conflict && all.isEmpty()
            revoke()
            computers = computers.map { all[it.id]?.takeIf { pc -> allowed(pc) } ?: it.offline() }
            save()
        }
    }

    /** What the main screen of a PC shows now, small, as for the tile on another PC. */
    fun look(pc: Computer): Bitmap = previews(pc, false).values.first()

    fun previews(pc: Computer, all: Boolean): Map<String, Bitmap> {
        // The host may change its privacy setting or screens while the picture is on its way.
        fun current() = pc.shows && allowed(pc) && pc in computers
        if (!current()) throw Refused(Refused.Reason.DENIED)
        val reply = ask(pc.address, pc.port, pc.id, JSONObject(mapOf("op" to "preview", "all" to all)))
        if (!reply.getBoolean("ok")) throw Refused(reply)
        val images = reply.getJSONObject("images")
        val screens = if (all) pc.monitors else pc.monitors.take(1)
        val picture = screens.mapNotNull { monitor ->
            images.optJSONObject(monitor.id)?.let { monitor.id to screen(it, pc.blurred) }
        }.toMap()
        if (!current()) throw Refused(Refused.Reason.DENIED)
        return picture
    }

    /**
     * Asks a PC for its picture, as service/viewer.cpp does it. The stream belongs to whoever has the certificate with this fingerprint, and ends if nobody calls [stay] for some
     * seconds. [answer] is asked as in [join], and with "" while the PC gets ready.
     */
    fun open(pc: Computer, fingerprint: String, monitor: String? = null, virtual: VirtualDisplay? = null,
             fallback: VirtualDisplay? = null,
             answer: (challenge: String, wrong: Boolean) -> String?): Picture {
        val question = JSONObject(mapOf("op" to "open", "certificate" to fingerprint))
        if (monitor != null) {
            require(virtual == null && pc.monitors.any { it.id == monitor })
            question.put("screen", monitor)
        }
        if (virtual != null) {
            require(pc.remote)
            question.put("screen", JSONObject(mapOf("feature" to "Remote", "width" to virtual.width, "height" to virtual.height, "fps" to virtual.fps)))
        }
        val last = System.nanoTime() + 120_000_000_000
        while (true) {
            keepUp(pc)
            if (!allowed(pc)) throw Refused(Refused.Reason.DENIED)
            val reply = ask(pc.address, pc.port, pc.id, question)
            // The last viewer can release its virtual screen just as Play asks for the main display.
            if (fallback != null && monitor == null && virtual == null && question.getString("op") == "open" &&
                !reply.getBoolean("ok") && reply.optBoolean("screenMissing")) {
                val now = meet(pc).first
                if (now.remote && !now.changing && now.monitors.isEmpty())
                    return open(now, fingerprint, virtual = fallback, answer = answer)
            }
            question.put("op", "poll").remove("credential")
            question.remove("screen")
            if (!reply.getBoolean("ok") || !allowed(pc)) throw Refused(reply)
            // See capture_port in core/display_target.h.
            if (reply.optBoolean("ready")) {
                if (monitor != null && monitor != reply.optString("screen")) {
                    close(pc, fingerprint)
                    throw Refused(Refused.Reason.DARK)
                }
                return Picture(pc.address, 48989 - 32 * reply.optInt("slot"), reply.getString("certificate"))
            }
            val challenge = reply.optString("challenge")
            val given = answer(challenge, reply.optBoolean("rejected"))
            if (given == null || System.nanoTime() > last) {
                close(pc, fingerprint)
                throw Refused(if (given == null) Refused.Reason.DENIED else Refused.Reason.LATE)
            }
            if (challenge == "pin" || challenge == "password") question.put("credential", given) else Thread.sleep(if (challenge.isEmpty()) 100 else 500)
        }
    }

    /** The stream goes on. False once the PC has ended it. */
    fun stay(pc: Computer, fingerprint: String): Boolean {
        if (removed || conflict || computers.none { it.id == pc.id }) return false
        try { keepUp(pc) } catch (error: Refused) { return false }
        if (removed || conflict) return false
        if (!allowed(pc)) throw IOException("PC offline")
        return ask(pc.address, pc.port, pc.id, JSONObject(mapOf("op" to "renew", "certificate" to fingerprint))).getBoolean("ok") && allowed(pc)
    }

    /** A separate authenticated feed. Its loss must never interrupt video or renew the stream. */
    fun activity(pc: Computer, fingerprint: String, running: () -> Boolean, show: (String, Int, Int, String) -> Unit) {
        if (!allowed(pc) || removed || conflict) return
        val request = JSONObject(mapOf("op" to "activity", "certificate" to fingerprint))
        val (line, first) = wire.call(pc.address, pc.port, pc.id, request.record())
        line.use {
            line.soTimeout = 3000
            val input = DataInputStream(line.getInputStream())
            var next = first
            while (running() && allowed(pc) && !removed && !conflict) {
                val data = JSONObject(String(next))
                if (!data.optBoolean("ok")) return
                val at = data.optJSONArray("at")
                val x = at?.optInt(0, -1) ?: -1
                val y = at?.optInt(1, -1) ?: -1
                val mouse = if (x in 0..65535 && y in 0..65535) data.optString("mouseBy").take(64) else ""
                show(mouse, x, y, data.optString("typingBy").take(64))
                val size = input.readInt()
                if (size !in 1..4096) return
                next = ByteArray(size).also(input::readFully)
            }
        }
    }

    /** A PC only streams to someone who has synced with it in the last 16 seconds. */
    private fun keepUp(pc: Computer) {
        if (recent(pc.id, 5)) return
        // A running stream only knows the connection address. Keep the saved LAN address when using Tailscale.
        val known = computers.find { it.id == pc.id } ?: return
        try { meet(known.copy(address = pc.address, port = pc.port)) }
        catch (error: Refused) { throw error }
        catch (error: Exception) { /* A dropped packet doesn't cancel a recent confirmation. */ }
    }

    fun close(pc: Computer, fingerprint: String) = runCatching { ask(pc.address, pc.port, pc.id, JSONObject(mapOf("op" to "close", "certificate" to fingerprint))) }

    /** To a feature on this PC, as the same feature on another PC would talk to it. Null if it isn't there or not allowed. See service/channels.h. */
    fun door(pc: Computer, feature: String): Socket? {
        if (removed || conflict) return null
        if (!allowed(pc)) throw IOException("PC offline")
        val (line, answer) = wire.call(pc.address, pc.port, pc.id, JSONObject(mapOf("op" to "channel", "feature" to feature)).record())
        val accepted = runCatching {
            line.soTimeout = 0
            JSONObject(String(answer)).getBoolean("ok")
        }.getOrDefault(false)
        synchronized(this) {
            if (accepted && allowed(pc)) {
                channels[line] = pc.id
                return line
            }
        }
        line.close()
        return null
    }

    // Include time spent asleep. A phone may wake up on a different network.
    private fun recent(id: String, seconds: Int) = met[id]?.let { SystemClock.elapsedRealtime() - it < seconds * 1000L } == true
    private fun allowed(pc: Computer) = !removed && !conflict && recent(pc.id, 16)

    // A PC with older rules may still be sending. Close our end as soon as access changes.
    private fun revoke() {
        if (removed || conflict || !joined) met.clear()
        else met.keys.retainAll(computers.filter(::allowed).map { it.id }.toSet())
        channels.entries.removeAll { (line, id) ->
            if (!met.containsKey(id)) runCatching { line.close() }
            line.isClosed
        }
    }

    private fun Computer.offline() = copy(online = false, shows = false, monitors = emptyList(), remote = false, changing = false, blurred = false, sharing = false)

    /** A card only hears calls in its own network, and this phone may be somewhere else. So every PC that is awake calls, too. */
    fun wake(pc: Computer) {
        for (other in computers) if (other.online && allowed(other)) runCatching { ask(other.address, other.port, other.id, JSONObject(mapOf("op" to "wake", "id" to pc.id))) }
    }

    /** The phone leaves for good, with a new key for whatever comes next. The PCs still list it until someone removes it there. */
    @Synchronized fun leave() {
        Identity.forget(key)
        file.delete()
        saved = ""
        hive = null
        computers = emptyList()
        removed = false
        conflict = false
        revoke()
        wire = Identity.open(key)
    }

    private fun ask(address: String, port: Int, pc: String, question: JSONObject) = JSONObject(String(wire.ask(address, port, pc, question.record())))

    /** Those that let this phone in, each with the PCs it named, and whether anyone said no. */
    private fun meetAll(some: List<Computer>): Pair<List<Pair<Computer, List<Computer>>>, Boolean> {
        val answers = ConcurrentLinkedQueue<Pair<Computer, List<Computer>>>()
        val no = java.util.concurrent.atomic.AtomicBoolean()
        // A PC that names many others must not keep this phone busy with all of them at once.
        for (part in some.chunked(32)) part.map { pc -> thread { try { answers += meet(pc) } catch (error: Refused) { no.set(true) } catch (error: Exception) { /* It isn't there. */ } } }.forEach(Thread::join)
        // At home the way through Tailscale would be a detour.
        return answers.sortedBy { it.first.run { address != home } }.distinctBy { it.first.id } to no.get()
    }

    private fun meet(pc: Computer): Pair<Computer, List<Computer>> {
        val me = wire
        val mine = hive ?: throw IOException("Not in a Hive")
        val answer = me.ask(pc.address, pc.port, pc.id, Hive.question(mine, pc.id, name.toByteArray()))
        val told = JSONObject(String(answer))
        if (!told.getBoolean("ok")) {
            // Stop sharing with this PC immediately, even if others still accept the phone.
            synchronized(this) {
                if (wire === me) {
                    met.remove(pc.id)
                    revoke()
                }
            }
            throw Refused(Refused.Reason.DENIED)
        }
        val here = pc.copy(name = told.getString("name"), outside = told.optString("outside").takeIf(::tailscale).orEmpty(), cards = told.optJSONArray("cards").strings().filter(card::matches),
            online = true, shows = told.optBoolean("canPreview"), remote = told.optString("screenMaker") == "Remote" && !told.optBoolean("sharing"),
            changing = told.optBoolean("screensChanging"), blurred = told.optBoolean("blurred"), sharing = told.optBoolean("sharing"), hosts = told.optBoolean("hosts", true),
            monitors = told.optJSONArray("screens").objects().also { require(it.size <= 32) }.map {
                val screen = Monitor(it.getString("id"), it.optString("name"))
                require(screen.id.matches(screenId) && screen.name.length <= 255 && screen.name.none(Char::isISOControl))
                screen
            }.also { screens -> require(screens.distinctBy { it.id }.size == screens.size) })
        synchronized(this) {
            if (wire !== me) throw IOException("The phone has left meanwhile")
            hive = Hive.meet(hive!!, pc.id, me.id, answer)
            removed = false
            list(here)
            if (conflict || computers.none { it.id == pc.id }) throw IOException("Hive access paused")
            met[pc.id] = SystemClock.elapsedRealtime()
        }
        return here to told.optJSONArray("others").objects().take(64).map { Computer(it.getString("id"), "", it.getString("address"), it.getInt("port")) }
            .filter { nearby(it.address) && computers.any { pc -> pc.id == it.id } }
    }

    /** All PCs of the Hive as it is now, with what is new about one of them. */
    private fun list(new: Computer) {
        val before = computers.associateBy { it.id } + (new.id to new)
        val members = Hive.members(hive!!)
        conflict = members == null
        computers = members?.filter { it != wire.id }?.map { before[it] ?: Computer(it) } ?: computers.map { it.offline() }
        revoke()
        save()
    }

    @Synchronized private fun save() {
        val now = JSONObject().put("hive", JSONObject(String(hive ?: return))).put("conflict", conflict)
            .put("computers", JSONArray(computers.map { JSONObject(mapOf("id" to it.id, "name" to it.name, "address" to it.home, "port" to it.port, "outside" to it.outside, "cards" to JSONArray(it.cards), "hosts" to it.hosts)) })).toString()
        if (now == saved) return
        val output = file.startWrite()
        try {
            output.write(now.toByteArray())
            file.finishWrite(output)
            saved = now
        } catch (error: IOException) { file.failWrite(output) }
    }

    /** Calls into every network this phone is in, see service/transport.cpp. Anyone can answer, so only a connection tells who it is. */
    private fun discover(): List<Computer> = DatagramSocket().use { socket ->
        socket.broadcast = true
        val nonce = ByteArray(16).also(SecureRandom()::nextBytes)
        val call = "CHUBBYLIGHT/2".toByteArray() + nonce
        NetworkInterface.getNetworkInterfaces().asSequence().filter { it.isUp }.flatMap { it.interfaceAddresses }.mapNotNull { it.broadcast }
            .forEach { runCatching { socket.send(DatagramPacket(call, call.size, InetSocketAddress(it, 49022))) } }
        val found = mutableListOf<Computer>()
        val end = System.nanoTime() + 800_000_000
        try {
            while (found.size < 64 && System.nanoTime() < end) {
                val reply = DatagramPacket(ByteArray(83), 83)
                socket.soTimeout = maxOf(1, ((end - System.nanoTime()) / 1_000_000).toInt())
                socket.receive(reply)
                if (reply.length != 82 || !reply.data.copyOf(16).contentEquals(nonce)) continue
                val id = String(reply.data, 18, 64)
                if (computers.any { it.id == id }) found += Computer(id, "", reply.address.hostAddress!!, ByteBuffer.wrap(reply.data).getShort(16).toInt() and 0xffff)
            }
        } catch (over: SocketTimeoutException) { }
        found
    }
}

/** Only pixels come over, never a file that something has to understand: three bytes each and the last row first, see service/preview.cpp. */
internal fun screen(image: JSONObject, blurred: Boolean = false): Bitmap {
    val (width, height) = image.getInt("w") to image.getInt("h")
    val edge = if (blurred) 16 else 640
    require(width in 1..edge && height in 1..edge)
    val pixels = Base64.getDecoder().decode(image.getString("pixels"))
    require(pixels.size == width * height * 3)
    fun part(at: Int) = pixels[at].toInt() and 255
    val colors = IntArray(width * height) { (3 * ((height - 1 - it / width) * width + it % width)).let { at -> Color.rgb(part(at + 2), part(at + 1), part(at)) } }
    return Bitmap.createBitmap(colors, width, height, Bitmap.Config.ARGB_8888)
}

private val card = Regex("[0-9A-F]{12}")
private val screenId = Regex("[0-9A-F]{64}")

private fun JSONArray?.strings() = if (this == null) emptyList() else List(length(), ::getString)

private fun JSONArray?.objects() = if (this == null) emptyList() else List(length()) { getJSONObject(it) }

internal fun JSONObject.record() = Hive.write(toString().toByteArray())

/** Tailscale's range, see core/network.h. */
internal fun tailscale(address: String) = InetAddresses.isNumericAddress(address) && InetAddresses.parseNumericAddress(address).address.let { it.size == 4 && it[0].toInt() == 100 && it[1].toInt() and 0xc0 == 0x40 }

/** Mobile networks use that range as well, but only Tailscale and its like bring a tunnel. */
private fun inTailscale() = NetworkInterface.getNetworkInterfaces().asSequence().any { card -> card.name.startsWith("tun") && card.isUp && card.inetAddresses.asSequence().any { tailscale(it.hostAddress!!) } }

/** Somewhere in the house, and never on the internet, whatever a code or another PC says. */
private fun nearby(address: String) = InetAddress.getByName(address).isSiteLocalAddress
