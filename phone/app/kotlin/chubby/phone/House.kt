package chubby.phone

import android.app.Application
import android.content.Context
import android.content.Intent
import android.graphics.BitmapFactory
import android.net.Uri
import android.widget.Toast
import android.os.Build
import android.provider.Settings
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import chubby.hive.Code
import chubby.hive.Computer
import chubby.hive.Message
import chubby.hive.Messages
import chubby.hive.Phone
import chubby.hive.Refused
import com.limelight.nvstream.http.ComputerDetails
import com.limelight.nvstream.wol.WakeOnLanSender
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext

internal fun Messages.sendText(context: Context, pc: Computer, text: String, seen: Set<String> = emptySet()): Boolean {
    if (write(pc, text, seen)) return true
    Toast.makeText(context, "Couldn’t save the message. Check available storage.", Toast.LENGTH_LONG).show()
    return false
}

/**
 * On the way into a Hive or to the picture of a PC, whose name is [pc] then. "ask" waits for someone at the PC, "pin" and "password" wait for the user here, "failed" says why it
 * didn't work.
 */
data class Way(val pc: String? = null, val step: String = "", val wrong: Boolean = false, val problem: String = "")

/** What the pages show. It stays while Android builds them anew, for example when the phone is turned. */
class House(private val app: Application) : AndroidViewModel(app) {
    val name = nameOf(app)
    private lateinit var phone: Phone
    private lateinit var messages: Messages
    private val heard: () -> Unit = { viewModelScope.launch { talks = messages.all } }
    private var talks by mutableStateOf(emptyMap<String, List<Message>>())
    // Counts are shared by the tab badge, conversation order and each row.
    private val unread by derivedStateOf { talks.mapValues { (_, list) -> list.count { it.new } } }
    fun unread(pc: Computer) = unread[pc.id] ?: 0

    // Decode each background once, off the UI thread, even if several cards need it.
    private val backgrounds = listOf("night.png", "dawn.png").map { asset ->
        viewModelScope.async(Dispatchers.IO, start = CoroutineStart.LAZY) {
            app.assets.open(asset).use(BitmapFactory::decodeStream).asImageBitmap()
        }
    }
    fun background(pc: Computer) = backgrounds[computers.indexOf(pc).coerceAtLeast(0) % backgrounds.size]
    private val answers = Channel<String?>(Channel.CONFLATED)
    var ready by mutableStateOf(false)
        private set
    var joined by mutableStateOf(false)
        private set
    var removed by mutableStateOf(false)
        private set
    var conflict by mutableStateOf(false)
        private set
    var computers by mutableStateOf(emptyList<Computer>())
        private set
    /** What the PCs show, by their ID, as it was when someone last opened these pages. */
    var screens by mutableStateOf(emptyMap<String, ImageBitmap>())
        private set
    var checking by mutableStateOf(true)
        private set
    /** The PCs that are being woken, by their ID. */
    var waking by mutableStateOf(emptySet<String>())
        private set
    var way by mutableStateOf<Way?>(null)
        private set
    /** The picture of a PC is ready. Android only lets the page someone looks at open another one. */
    var stream by mutableStateOf<Intent?>(null)

    init {
        viewModelScope.launch {
            withContext(Dispatchers.IO) { phone = phoneOf(app); messages = messagesOf(app) }
            messages.listeners += heard
            heard()
            show()
            ready = true
        }
    }

    private fun show() {
        joined = phone.joined
        removed = phone.removed
        conflict = phone.conflict
        // Who has never answered has no name yet: a PC that was always off, or another phone.
        computers = if (conflict) emptyList() else phone.computers.filter { it.name.isNotEmpty() }.sortedBy { it.name.lowercase() }
        // A PC that is locked, off or no longer allows it takes its picture back.
        screens = screens.filterKeys { id -> computers.any { it.id == id && it.shows } }
    }

    override fun onCleared() {
        answers.close()
        if (ready) messages.listeners -= heard
    }

    fun with(pc: Computer) = talks[pc.id].orEmpty()
    fun write(pc: Computer, text: String) = messages.sendText(app, pc, text)
    fun write(pc: Computer, files: List<Uri>) = viewModelScope.launch {
        if (!withContext(Dispatchers.IO) { messages.write(pc, files) })
            Toast.makeText(app, "Could not queue the files. Check available storage.", Toast.LENGTH_LONG).show()
    }
    fun read(pc: Computer, ids: List<String>) = messages.read(pc.id, ids)

    /** For as long as someone looks at the pages. */
    suspend fun watch() = coroutineScope {
        Stream.problem?.let { way = Way(step = "failed", problem = it) }
        Stream.problem = null
        val asked = mutableMapOf<String, Computer>()
        try {
            while (true) {
                withContext(Dispatchers.IO) { runCatching { phone.lookAround() } }
                messages.touch(phone.computers.filter { it.online })
                show()
                checking = false
                waking = waking.filterTo(mutableSetOf()) { id -> computers.any { it.id == id && !it.online } }
                val showing = computers.filter { it.shows }
                asked.keys.retainAll(showing.map { it.id })
                for (pc in showing) {
                    if (asked[pc.id] == pc) continue
                    asked[pc.id] = pc
                    screens -= pc.id
                    launch {
                        val image = withContext(Dispatchers.IO) { runCatching { phone.look(pc).asImageBitmap() }.getOrNull() }
                        if (asked[pc.id] !== pc) return@launch
                        if (image != null) screens += pc.id to image else asked.remove(pc.id)
                    }
                }
                delay(4000)
            }
        } finally {
            screens = emptyMap()
            messages.touch(emptyList())
        }
    }

    fun join(text: String) {
        val code = Code.read(text) ?: return run { way = Way(step = "failed", problem = "This isn’t a code of ChubbyLight.") }
        go(Way()) {
            val anew = phone.removed
            phone.join(code, it)
            // The waiting ones would now come from someone else.
            if (anew) messages.forget()
        }
    }

    /** A wake request has no acknowledgement. */
    fun wake(pc: Computer) {
        if (pc.id in waking || pc.online || pc.cards.isEmpty() || pc !in computers) return
        waking += pc.id
        viewModelScope.launch {
            withContext(Dispatchers.IO) {
                for (card in pc.cards) runCatching {
                    WakeOnLanSender.sendWolPacket(ComputerDetails().apply { macAddress = card.chunked(2).joinToString(":"); localAddress = ComputerDetails.AddressTuple(pc.home, 9) })
                }
                phone.wake(pc)
            }
            delay(15000)
            waking -= pc.id
        }
    }

    suspend fun previews(pc: Computer) = withContext(Dispatchers.IO) {
        runCatching { phone.previews(pc, true).mapValues { it.value.asImageBitmap() } }.getOrDefault(emptyMap())
    }

    fun open(pc: Computer, monitor: String? = null, virtual: Boolean = false) {
        if (!pc.online || pc.changing || pc !in computers || (virtual && !pc.remote)) return
        go(Way(pc.name)) { stream = Stream.open(app, phone, pc, monitor, virtual, it) }
    }

    private fun go(start: Way, work: (answer: (String, Boolean) -> String?) -> Unit) {
        if (way != null) return
        way = start
        answers.tryReceive()  // One that came too late for an earlier question.
        viewModelScope.launch {
            var cancelled = false
            val problem = withContext(Dispatchers.IO) {
                try {
                    work { challenge, wrong ->
                        way = start.copy(step = challenge, wrong = wrong)
                        val given = if (challenge == "pin" || challenge == "password") runBlocking {
                            kotlinx.coroutines.withTimeoutOrNull(120_000L) { answers.receiveCatching().getOrNull() }
                        } else if (!isActive || answers.tryReceive().isSuccess) null else ""
                        given.also { cancelled = it == null }
                    }
                    null
                } catch (error: Refused) {
                    when (error.reason) {
                        Refused.Reason.WRONG, Refused.Reason.EXPIRED -> "This code isn’t valid any more. Choose “Add device” on the PC again."
                        Refused.Reason.LIMITED -> "Too many attempts. Wait a minute and try again."
                        Refused.Reason.LATE -> "Nobody answered in time."
                        Refused.Reason.LOCKED -> "Sign in or unlock ${start.pc} first, then try again."
                        Refused.Reason.BUSY -> "The display setup on ${start.pc} is busy. Reopen the screen picker and try again."
                        Refused.Reason.DARK -> "That screen is no longer available on ${start.pc}."
                        Refused.Reason.VIRTUAL -> "Couldn’t create a virtual display. Check the SudoVDA driver on ${start.pc}."
                        Refused.Reason.LEAVING -> "${start.pc} is shutting down or restarting."
                        Refused.Reason.DENIED -> if (start.pc == null) "Joining wasn’t approved." else "${start.pc} doesn’t accept streams from this phone at the moment."
                    }
                } catch (error: Exception) {
                    if (start.pc == null) "Can’t reach the PC. Connect this phone to the same network and keep “Add device” open." else "Can’t reach ${start.pc}. Check that it’s on and in the same network."
                }
            }
            show()
            way = problem?.takeUnless { cancelled }?.let { start.copy(step = "failed", problem = it) }
        }
    }

    /** What the user entered, or null to give up. */
    fun answer(text: String?) {
        when (way?.step) {
            null, "failed" -> way = null
            else -> {
                way = Way(way?.pc)
                answers.trySend(text)
            }
        }
    }

    fun leave() = viewModelScope.launch {
        withContext(Dispatchers.IO) { phone.leave(); messages.forget() }
        show()
    }

    companion object {
        private var shared: Phone? = null
        private var talks: Messages? = null
        private fun nameOf(context: Context): String = Settings.Global.getString(context.contentResolver, Settings.Global.DEVICE_NAME)?.ifBlank { null } ?: Build.MODEL

        /** One for the whole app, because a stream has a page of its own. */
        @Synchronized fun phoneOf(context: Context) = shared ?: Phone(context.noBackupFilesDir, nameOf(context)).also { shared = it }
        @Synchronized fun messagesOf(context: Context) = talks ?: Messages(context.applicationContext, context.noBackupFilesDir) { phoneOf(context).door(it, "Messenger") }.also { talks = it }
    }
}
