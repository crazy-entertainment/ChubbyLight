package chubby.phone

import androidx.activity.compose.setContent
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.Density
import androidx.compose.runtime.MutableState
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.unit.dp
import androidx.lifecycle.ViewModelProvider
import chubby.hive.Monitor
import android.app.Activity
import android.app.AlertDialog
import android.app.Instrumentation
import android.content.ClipData
import android.content.ClipDescription
import android.content.ClipboardManager
import android.content.DialogInterface
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.os.Bundle
import android.os.PersistableBundle
import android.os.SystemClock
import android.util.Log
import android.view.InputDevice
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.accessibility.AccessibilityNodeInfo
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.TextView
import androidx.compose.ui.geometry.Offset
import androidx.core.content.FileProvider
import chubby.hive.Clipboard
import chubby.hive.Computer
import chubby.hive.Message
import chubby.hive.Messages
import chubby.phone.Gestures.Slide
import com.limelight.Game
import com.limelight.R
import com.limelight.utils.SpinnerDialog
import java.io.File
import java.io.FilterOutputStream
import java.net.ServerSocket
import java.net.Socket
import org.json.JSONObject

/**
 * What fingers do. With the name of a PC (-e pc) it also opens the stream of it and touches it with real fingers. It says what should arrive there, so only do that with a PC
 * that shows a test page. It must be an app that is a member already.
 * With -e outside it opens the stream of that PC through Tailscale, although both are at home. Tailscale has to be on here and there.
 * On a virtual phone in English (-e buttons yes) it tries the button of the microphone and answers what Android asks, and then messages during a stream. The app must be new there.
 * With -e copies 10.0.2.2:<port> a virtual phone copies and pastes with the PC that copy-test.exe --phone plays there. It changes the clipboard of the phone.
 */
class Touch : Instrumentation() {
    private val report = StringBuilder()
    private var name: String? = null
    private var outside: String? = null
    private var picker = false
    private var buttons = false
    private var publicPreview = false
    private var copies: String? = null
    private val silence by lazy { ServerSocket(0) }

    override fun onCreate(arguments: Bundle) {
        name = arguments.getString("pc")
        outside = arguments.getString("outside")
        picker = arguments.containsKey("picker")
        buttons = arguments.containsKey("buttons")
        publicPreview = arguments.containsKey("publicPreview")
        copies = arguments.getString("copies")
        start()
    }

    override fun onStart() {
        val outcome = runCatching {
            gestures()
            if (picker) picker()
            name?.let(::stream)
            outside?.let(::outside)
            if (buttons) {
                require(!File(targetContext.noBackupFilesDir, "hive.json").exists())
                licenses(); choices(); messages(); microphone()
            }
            copies?.let(::copies)
            if (publicPreview) {
                val page = Web.load("https://ogp.me/")
                check(page?.title == "Open Graph protocol" && page.image != null, "live title and image over HTTPS")
            }
        }
        report.append(outcome.exceptionOrNull()?.let(Log::getStackTraceString) ?: "DONE").append('\n')
        finish(if (outcome.isSuccess) Activity.RESULT_OK else Activity.RESULT_CANCELED, Bundle().apply { putString("stream", report.toString()) })
    }

    private fun check(good: Boolean, what: String) {
        if (!good) throw AssertionError("Failed: $what")
        report.append("PASS $what\n")
    }

    private fun gestures() {
        val slides = mutableListOf<Slide>()
        var zoom = 1f
        val gestures = Gestures(20f, { factor, _, _ -> zoom *= factor }, slides::add)
        /** Fingers next to each other that go this far, all of them or only the last one. */
        fun move(count: Int, by: Offset, last: Boolean = false): Boolean {
            for (step in 0..10) gestures.feed(List(count) { Offset(100f + 100 * it, 500f) + if (!last || it == count - 1) by * (step / 10f) else Offset.Zero })
            return gestures.taken.also { gestures.feed(emptyList()) }
        }
        check(!move(1, Offset(300f, 0f)) && !move(2, Offset(0f, 300f)) && zoom == 1f && slides.isEmpty(), "one finger and scrolling with two stay Moonlight's")
        check(move(2, Offset(100f, 0f), last = true) && zoom in 1.5f..2f, "two fingers that part look closer")
        check(move(2, Offset(-50f, 0f), last = true) && zoom in 0.9f..1.1f, "and back again")
        for (way in listOf(Offset(-200f, 9f), Offset(200f, 9f), Offset(9f, -200f), Offset(9f, 200f))) move(3, way)
        check(slides == listOf(Slide.LEFT, Slide.RIGHT, Slide.UP, Slide.DOWN), "three fingers slide each way, once")
        check(!move(3, Offset(5f, 5f)) && slides.size == 4, "a tap with three stays Moonlight's")
    }

    // Standalone on a fresh emulator. No real peers or network sessions.
    private fun picker() {
        require(!File(targetContext.noBackupFilesDir, "hive.json").exists())
        val page = startActivitySync(Intent(targetContext, Main::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) as Main
        lateinit var house: House
        runOnMainSync { house = ViewModelProvider(page)[House::class.java] }
        wait("the launcher") { house.ready }
        val pc = Computer("a", "Studio PC", cards = listOf("000000000000"))
        val online = pc.copy(online = true, monitors = listOf(Monitor("a", "Desk monitor"), Monitor("b", "TV")), remote = true)
        check(!online.needsVirtualDisplay && online.copy(monitors = emptyList()).needsVirtualDisplay &&
            !online.copy(monitors = emptyList(), remote = false).needsVirtualDisplay,
            "quick play uses an automatic virtual display only when supported and no monitor is connected")
        check(online.quickMonitor == "a" && online.copy(sharing = true).quickMonitor == null,
            "quick play asks for the current main screen when a shared monitor could be closing")
        @Suppress("UNCHECKED_CAST")
        fun <T> state(name: String, value: T) = runOnMainSync {
            val field = House::class.java.getDeclaredField(name + "\$delegate").apply { isAccessible = true }
            (field.get(house) as MutableState<T>).value = value
        }
        fun show(first: Computer) = state("computers", listOf(first, Computer("b", "Living Room", online = true), Computer("c", "Laptop")))
        fun find(label: String) = node(uiAutomation.rootInActiveWindow, label)
        fun tap(label: String) = wait(label) { press(find(label)) }
        fun shot(name: String) {
            SystemClock.sleep(500)
            val bitmap = uiAutomation.takeScreenshot()
            File(targetContext.cacheDir, "$name.png").outputStream().use { bitmap.compress(Bitmap.CompressFormat.PNG, 100, it) }
            bitmap.recycle()
        }
        fun bounds() = android.graphics.Rect().also { tile(uiAutomation.rootInActiveWindow, pc.name)!!.getBoundsInScreen(it) }
        show(pc)
        state("checking", false)
        runOnMainSync { page.setContent { Box(Modifier.fillMaxSize().background(Night)) { Places(house) } } }
        wait("offline tile") { tile(uiAutomation.rootInActiveWindow, pc.name) != null }
        shot("offline")
        tap("Settings")
        wait("stream settings") { find("1080p") != null }
        shot("stream-settings")
        tap("720p")
        val prefs = settingsOf(targetContext)
        wait("save resolution") { prefs.getString(RESOLUTION, null) == "1280x720" }
        tap("Back")
        wait("computers after settings") { tile(uiAutomation.rootInActiveWindow, pc.name) != null }
        state("computers", listOf(pc, Computer("d", "Note PC", online = true, hosts = false)))
        wait("the count without it") { find("0 of 1 online") != null }
        check(tile(uiAutomation.rootInActiveWindow, "Note PC") == null, "a PC that shares no screen is not offered for streaming")
        show(pc)
        wait("all PCs again") { find("1 of 3 online") != null }
        val before = bounds()
        state("waking", setOf(pc.id))
        shot("waking")
        check(bounds() == before, "wake keeps the card in place")
        state("waking", emptySet<String>())
        show(online)
        shot("online")
        check(bounds() == before, "going online keeps the card in place")
        tile(uiAutomation.rootInActiveWindow, pc.name)!!.performAction(AccessibilityNodeInfo.ACTION_CLICK)
        wait("chooser") { find("Desk monitor") != null }
        shot("chooser")
        val savedRate = choicesOn(targetContext).first { it.key == FRAME_RATE }.of(prefs)
        tap("720p · $savedRate FPS")
        wait("stream quality controls") { find("1080p") != null }
        shot("quick-settings")
        tap("1080p")
        wait("new stream summary") { find("1080p · $savedRate FPS") != null }
        check(prefs.getString(RESOLUTION, null) == "1920x1080", "quick controls and Settings share the same defaults")
        uiAutomation.performGlobalAction(android.accessibilityservice.AccessibilityService.GLOBAL_ACTION_BACK)
        wait("only quality closes") { find("Resolution") == null && find("Desk monitor") != null }
        tap("Next screen")
        wait("next screen") { find("TV") != null }
        shot("next")
        show(online.copy(monitors = emptyList()))
        wait("the chosen monitor disappeared") { find("Screen unavailable") != null }
        show(online)
        wait("the chosen monitor returned") { find("TV") != null }
        tap("Previous screen")
        wait("previous screen") { find("Desk monitor") != null }
        check(house.way == null && house.stream == null, "flipping screens starts no stream")
        tap("Replace physical screens with a virtual display")
        wait("virtual display") { find("Virtual display") != null }
        shot("virtual")
        tap("Close")
        show(online.copy(monitors = online.monitors.take(1), remote = false))
        wait("single monitor") { tile(uiAutomation.rootInActiveWindow, pc.name)?.performAction(AccessibilityNodeInfo.ACTION_CLICK) == true }
        wait("single screen options") { find("Desk monitor") != null && find("Stream") != null }
        check(house.way == null && find("Next screen") == null, "one screen still waits for Stream")
        shot("single")
        tap("Close")
        show(online.copy(remote = false, sharing = true))
        wait("sharing") { find("Sharing") != null }
        tile(uiAutomation.rootInActiveWindow, pc.name)!!.performAction(AccessibilityNodeInfo.ACTION_CLICK)
        tap("Next screen")
        wait("shared screen choice") { find("TV") != null && find("Join stream") != null }
        check(house.stream == null && find("Replace physical screens with a virtual display") == null, "joining can choose a screen without replacing the active layout")
        shot("sharing")
        tap("Close")
        val files = albumFiles()
        check(albums(files).map { it.size } == listOf(5, 1), "only the photos from this batch form an album")
        state("talks", mapOf(pc.id to files))
        tap("Messages")
        wait("chat list") { find("You: Voice note.wav") != null }
        tap(pc.name)
        wait("album") { find("5 photos") != null }
        wait("duration before playing") { find("0:13") != null }
        tap("1×")
        tap("1.5×")
        tap("2×")
        wait("original speed") { find("1×") != null }
        check(find("0:13") != null, "choosing a speed does not start voice playback")
        val seek = Bundle().apply { putFloat(AccessibilityNodeInfo.ACTION_ARGUMENT_PROGRESS_VALUE, .5f) }
        check(find("Playback position")!!.performAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_SET_PROGRESS.id, seek), "scrub before playing")
        wait("halfway") { find("0:06") != null }
        shot("album")
        tap("Play voice note")
        fun progress() = find("Playback position")?.rangeInfo?.current ?: 0f
        wait("voice playback after seek") { progress() > .51f }
        tap("1×")
        tap("1.5×")
        wait("double speed") { find("2×") != null && progress() > .58f }
        shot("voice-double-speed")
        tap("Pause voice note")
        wait("voice paused") { find("Play voice note") != null }
        check(progress() > .58f, "changing speed and pausing keeps the position")
        tap("Picture 3.png")
        wait("third photo enlarged") { find("3 of 5") != null }
        shot("gallery")
        uiAutomation.performGlobalAction(android.accessibilityservice.AccessibilityService.GLOBAL_ACTION_BACK)
        wait("back to composer") { find("Record voice note") != null }
        uiAutomation.grantRuntimePermission(targetContext.packageName, android.Manifest.permission.RECORD_AUDIO)
        shot("voice-ready")
        fun startNote() {
            tap("Record voice note")
            wait("recording timer") { find("0:01") != null }
        }
        startNote()
        shot("voice-recording")
        tap("Cancel recording")
        wait("composer after cancellation") { find("Record voice note") != null }
        check(House.messagesOf(targetContext).with(pc.id).isEmpty() &&
            targetContext.cacheDir.listFiles().orEmpty().none { it.name.startsWith("voice-") && it.extension == "m4a" }, "cancel discards the recording")
        startNote()
        tap("Send voice note")
        val messages = House.messagesOf(targetContext)
        wait("one pending note") { messages.with(pc.id).size == 1 }
        val note = messages.with(pc.id).single()
        val recorded = kotlinx.coroutines.runBlocking { waveform(targetContext, android.net.Uri.parse(note.file)) }
        check(note.waits && note.text == "Voice note.m4a" && recorded.duration >= 500 && recorded.peaks.size == 96,
            "the queued AAC voice note decodes and has a waveform")
        shot("voice-sent")
        startNote()
        uiAutomation.performGlobalAction(android.accessibilityservice.AccessibilityService.GLOBAL_ACTION_BACK)
        wait("back discards the draft") { find("Record voice note") != null }
        check(messages.with(pc.id).size == 1, "Back sends nothing")
        val link = "https://youtu.be/demo_ab-123?si=abcdefghijklmnopqrstuvwxyz1234567890&t=73"
        val landscape = targetContext.assets.open("dawn.png").use(BitmapFactory::decodeStream).asImageBitmap()
        val card = Card("A quiet evening in the mountains", landscape, "Studio Stories")
        runOnMainSync { page.setContent {
            Column(Modifier.fillMaxSize().background(Night).padding(24.dp)) {
                LinkContent(link, card, true)
                LinkContent("$link&more=1", null, true)
            }
        } }
        wait("link preview") { find(card.title) != null && find(link) != null }
        fun rect(label: String) = android.graphics.Rect().also { find(label)!!.getBoundsInScreen(it) }
        check(rect(link).height() < rect("$link&more=1").height(), "only a link with a preview fits on one line")
        shot("link")
        check(find(link)!!.performAction(AccessibilityNodeInfo.ACTION_LONG_CLICK), "long press copies a preview link")
        wait("the complete URL on the clipboard") {
            targetContext.getSystemService(ClipboardManager::class.java).primaryClip?.getItemAt(0)?.text?.toString() == link
        }
        runOnMainSync { page.setContent {
            CompositionLocalProvider(LocalDensity provides Density(LocalDensity.current.density, 1.5f)) {
                Column(Modifier.width(320.dp).background(Night).padding(12.dp)) {
                    StreamDefaults(targetContext).Controls()
                }
            }
        } }
        wait("large text") { find("Balanced") != null && find("Smooth") != null }
        check(rect("Balanced").bottom <= rect("Smooth").top, "frame pacing wraps into rows on a narrow phone with large text")
        shot("large-font")
        runOnMainSync { page.finish() }
    }

    private fun albumFiles(): List<Message> {
        val folder = File(targetContext.cacheDir, "copies").apply { mkdirs() }
        fun uri(file: File) = FileProvider.getUriForFile(targetContext, "${targetContext.packageName}.copies", file)
        val pictures = listOf(4f, .43f, 2.3f, 1f, 1.25f).mapIndexed { i, ratio ->
            val file = File(folder, "Picture ${i+1}.png")
            val image = targetContext.assets.open(if (i % 2 == 0) "dawn.png" else "night.png").use(BitmapFactory::decodeStream)
            val width = minOf(image.width, (image.height * ratio).toInt())
            val height = minOf(image.height, (width / ratio).toInt())
            val crop = Bitmap.createBitmap(image, (image.width-width)/2, (image.height-height)/2, width, height)
            file.outputStream().use { crop.compress(Bitmap.CompressFormat.PNG, 100, it) }
            Message("image$i", false, 1798018582816, file.name, false, uri(file).toString(), batch = "album")
        }
        val voice = File(folder, "Voice note.wav")
        val bytes = 13500 * 16
        val wav = java.nio.ByteBuffer.allocate(bytes + 44).order(java.nio.ByteOrder.LITTLE_ENDIAN)
        wav.put("RIFF".toByteArray()).putInt(bytes + 36).put("WAVEfmt ".toByteArray()).putInt(16)
        wav.putShort(1).putShort(1).putInt(8000).putInt(16000).putShort(2).putShort(16)
        wav.put("data".toByteArray()).putInt(bytes)
        repeat(bytes / 2) { wav.putShort(if (it % 1500 == 0) (it % 6700).toShort() else 0) }
        voice.writeBytes(wav.array())
        val wave = kotlinx.coroutines.runBlocking { waveform(targetContext, uri(voice)) }
        check(wave.duration == 13500 && wave.peaks.size == 96 && wave.peaks.toSet().size > 2, "96 measured peaks from a PCM recording")
        return pictures + Message("voice", true, 1798018642816, voice.name, false, uri(voice).toString(), read = true)
    }

    private fun open(name: String): Activity {
        val opened = addMonitor(Stream::class.java.name, null, false)
        targetContext.startActivity(Intent(targetContext, Main::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        wait("the tile of $name") { tile(uiAutomation.rootInActiveWindow, name)?.performAction(AccessibilityNodeInfo.ACTION_CLICK) == true }
        wait("the stream options of $name") {
            val root = uiAutomation.rootInActiveWindow
            tile(root, name) == null && press(node(root, "Stream") ?: node(root, "Join stream"))
        }
        return connected(opened.lastActivity ?: opened.waitForActivityWithTimeout(20000) ?: throw AssertionError("No stream: ${Stream.problem}"))
    }

    private fun connected(page: Activity): Activity {
        val connected = Game::class.java.getDeclaredField("connected").apply { isAccessible = true }
        wait("the connection") { connected.getBoolean(page) }
        return page
    }

    private fun outside(name: String) {
        val phone = House.phoneOf(targetContext)
        phone.lookAround()
        val pc = phone.computers.single { it.name == name }
        check(pc.online && pc.outside.isNotEmpty() && pc.address != pc.outside, "a PC at home is found at home, although Tailscale is on")
        val away = pc.copy(address = pc.outside)
        check(phone.look(away).width > 0, "through Tailscale it shows its picture")
        val page = connected(startActivitySync(Stream.open(targetContext, phone, away) { _, _ -> null }.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)))
        SystemClock.sleep(12000)
        check(!page.isFinishing && Stream.problem == null, "and its stream, which goes on")
        page.press("Leave")
        wait("the end") { page.isDestroyed }
    }

    /** The flamingo only shows its buttons for some seconds. */
    private fun Activity.button(what: String): View {
        fun find(what: String) = ArrayList<View>().also { window.decorView.findViewsWithText(it, what, View.FIND_VIEWS_WITH_CONTENT_DESCRIPTION) }.singleOrNull()
        return find(what) ?: find("ChubbyLight")!!.performClick().let { find(what)!! }
    }

    private fun Activity.press(what: String) = runOnMainSync { button(what).performClick() }

    /** The page of a stream from a PC that never says anything, so it waits for some seconds. */
    private fun nowhere(): Activity {
        val (nowhere, port) = "127.0.0.1" to silence.localPort
        // Opening a real stream has already synced with its PC. Simulate that single step
        // so renewal reaches the silent socket while the test interacts with the toolbar.
        val phone = House.phoneOf(targetContext)
        val id = phone.computers.first().id
        @Suppress("UNCHECKED_CAST")
        val met = phone.javaClass.getDeclaredField("met").apply { isAccessible = true }.get(phone) as MutableMap<String, Long>
        met[id] = android.os.SystemClock.elapsedRealtime()
        return startActivitySync(Intent(targetContext, Stream::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            .putExtra(Game.EXTRA_HOST, nowhere).putExtra(Game.EXTRA_PORT, port).putExtra(Game.EXTRA_HTTPS_PORT, port).putExtra(Game.EXTRA_APP_NAME, "Desktop").putExtra(Game.EXTRA_APP_ID, 1)
            .putExtra(Game.EXTRA_UNIQUEID, "").putExtra(Game.EXTRA_PC_UUID, id).putExtra(Game.EXTRA_PC_NAME, "Nowhere").putExtra("HivePort", port).putExtra("Fingerprint", ""))
    }

    private fun licenses() {
        val names = targetContext.assets.list("licenses")!!
        val texts = names.map { name -> targetContext.assets.open("licenses/$name").reader().use { it.readText() } }
        check(texts.size > 5 && texts.all { it.length > 900 } && texts.any { "GNU GENERAL PUBLIC LICENSE" in it }, "the licenses came along with the app")
    }

    private fun choices() {
        val settings = settingsOf(targetContext)
        val (size, rate, pacing, codec) = choicesOn(targetContext)
        check(pacing.of(settings) == "latency" && codec.of(settings) == "auto", "frame pacing and video format keep the engine defaults")
        check(size.of(settings) == "1920x1080" && rate.of(settings) == rate.options.values.last(), "a new phone starts with 1080p and as many pictures as its screen shows")
        val before = settings.all
        try {
            settings.edit().putString(size.key, "3840x2160").putString(rate.key, "1000").commit()
            check(size.of(settings) == "3840x2160" && rate.of(settings) == rate.options.values.last(), "a choice stays, and what is none counts as nothing")
        } finally {
            settings.edit().putString(size.key, before[size.key] as String?).putString(rate.key, before[rate.key] as String?).commit()
        }
    }

    private fun messages() {
        check(videoId("https://youtu.be/demo_ab-123?t=73") == "demo_ab-123" &&
            videoId("https://www.youtube.com/watch?v=demo_ab-123") == "demo_ab-123" &&
            videoId("https://youtube.com.example.org/watch?v=demo_ab-123") == null, "only YouTube links supply video IDs")
        check(!settingsOf(targetContext).getBoolean(Web.key, false) && Web.eligible("https://www.example.org/page") &&
            !Web.eligible("https://localhost/") && !Web.eligible("http://www.example.org/") &&
            !Web.allowed(byteArrayOf(10,0,0,1)) && Web.allowed(byteArrayOf(8,8,8,8)), "web previews are opt-in and public HTTPS only")
        val card = Web.card("https://www.example.org/", """<title>Fallback</title><meta content="A &amp; B" property="og:title">""".toByteArray())
        check(org.json.JSONObject(String(card)).getString("title") == "A & B" &&
            String(Web.card("https://www.example.org/", "<body>Nothing".toByteArray())) == "null", "use shared metadata or leave the link alone")
        val hive = File(targetContext.noBackupFilesDir, "hive.json")
        check(!hive.exists(), "the app is new here")
        val (one, two) = "A".repeat(64) to "B".repeat(64)
        fun pc(id: String, name: String) = """{"id":"$id","name":"$name","address":"","port":0}"""
        hive.writeText("""{"hive":{},"computers":[${pc(one, "Studio")},${pc(two, "Living Room")}]}""")
        val messages = House.messagesOf(targetContext)
        /** As if a PC had brought it. */
        fun arrive(pc: String, id: String, text: String, file: String? = null) {
            val new = Message(id, false, 5, text, true, file)
            Messages::class.java.declaredMethods.single { it.name == "change" }.apply { isAccessible = true }.invoke(messages, pc, { some: List<Message> -> some + new })
        }
        arrive(one, "1", "from before")
        val page = nowhere()
        fun views(view: View): List<View> = listOf(view) + ((view as? ViewGroup)?.run { List(childCount, ::getChildAt).flatMap(::views) } ?: emptyList())
        val bubble = views(page.window.decorView).filterIsInstance<Bubble>().single()
        fun says() = views(bubble).filterIsInstance<TextView>().map { it.text.toString() }
        val options = Bubble::class.java.getDeclaredField("options").apply { isAccessible = true }
        fun choose(vararg selections: String, apply: Boolean = true) {
            runOnMainSync {
                page.button("Message notifications").performClick()
                val dialog = options.get(bubble) as AlertDialog
                val controls = views(dialog.window!!.decorView).filterIsInstance<TextView>()
                for (selection in selections) controls.single { it.text.toString() == selection }.performClick()
                dialog.getButton(if (apply) DialogInterface.BUTTON_POSITIVE else DialogInterface.BUTTON_NEGATIVE).performClick()
            }
            waitForIdleSync()
        }
        SystemClock.sleep(500)
        check(!bubble.isShown, "what came before the stream waits outside of it")
        arrive(two, "2", "Dinner is ready")
        wait("the bubble fades in") { bubble.isShown && bubble.alpha == 1f && says().containsAll(listOf("Living Room", "Dinner is ready")) }
        arrive(one, "3", "Later")
        arrive(two, "4", "Are you <b>coming</b>?")
        wait("the second line") { "Dinner is ready\nAre you <b>coming</b>?" in says() }
        check("Studio" !in says(), "the flamingo says what someone writes, one PC at a time")
        arrive(two, "6", "menu.pdf", "content://test/menu.pdf")
        arrive(two, "7", "photo.png", "content://test/photo.png")
        wait("both filenames") { says().containsAll(listOf("menu.pdf", "photo.png")) }
        check("Saved to Downloads" !in says() && views(bubble).count { it.contentDescription == "Open Downloads" && it.isClickable } == 2 && "Dinner is ready\nAre you <b>coming</b>?" in says(),
            "each incoming file has its own Downloads action and stays separate from the chat")
        SpinnerDialog.closeDialogs(page)
        val reply = views(bubble).filterIsInstance<EditText>().single()
        val picture = page.findViewById<View>(R.id.surfaceView)
        wait("the stream to have focus") { page.hasWindowFocus() }
        runOnMainSync { reply.requestFocus() }
        check(page.currentFocus === reply, "what is typed goes into the answer")
        fingers(IntArray(2).also(picture::getLocationOnScreen).let { Offset(it[0] + picture.width / 2f, it[1] + picture.height * 0.2f) }, Offset.Zero)
        wait("the focus") { page.currentFocus === picture }
        runOnMainSync { reply.setText("Draft") }
        val studio = Computer(one, "Studio")
        val livingRoom = Computer(two, "Living Room")
        check(MessageNotifications.style(targetContext, livingRoom) == BubbleStyle.CLASSIC, "the default bubble is Classic")
        choose("Use global (On)", "Windows XP", apply = false)
        check(reply.text.toString() == "Draft" && messages.with(two).count { it.new } == 4,
            "opening and canceling notifications keeps the draft and unread count")
        check(MessageNotifications.style(targetContext, livingRoom) == BubbleStyle.CLASSIC, "cancel leaves the saved appearance alone")
        val prefs = settingsOf(targetContext)
        prefs.edit().putString(MessageNotifications.GLOBAL_STYLE_KEY, BubbleStyle.MODERN.name).apply()
        choose("Windows XP")
        val heading = views(bubble).filterIsInstance<TextView>().single { it.text.toString() == "Living Room" }
        wait("the XP title color") { heading.currentTextColor == BubbleStyle.WINDOWS_XP.headerInk }
        check(MessageNotifications.style(targetContext, studio) == BubbleStyle.MODERN && reply.text.toString() == "Draft",
            "an XP override applies to this bubble and leaves another conversation on its global skin")
        choose("Use global (Modern)")
        wait("the modern bubble") { heading.currentTextColor == BubbleStyle.MODERN.headerInk }
        prefs.edit().remove(MessageNotifications.GLOBAL_STYLE_KEY).apply()
        runOnMainSync { reply.text.clear() }
        wait("the options to close") { page.hasWindowFocus() && options.get(bubble) == null }
        runOnMainSync { reply.requestFocus() }
        runOnMainSync { reply.setText("Five minutes"); reply.onEditorAction(EditorInfo.IME_ACTION_SEND) }
        check(page.currentFocus == null || page.currentFocus === page.findViewById(R.id.surfaceView), "the keyboard belongs to the PC again")
        check(messages.with(two).run { none { it.new } && last().waits && last().text == "Five minutes" } && says().any { it.endsWith("You: Five minutes") }, "an answer goes to that PC only")
        wait("the next one") { "Studio" in says() && "Later" in says() }
        runOnMainSync { reply.setText("Yes"); reply.onEditorAction(EditorInfo.IME_ACTION_SEND) }
        check(messages.with(one).single { it.new }.id == "1", "and whatever wasn't in the bubble stays new")
        arrive(two, "5", "Good")
        runOnMainSync { page.button("Close").performClick() }
        wait("the last one") { "Good" in says() }
        runOnMainSync {
            page.button("Close").performClick()
            check(bubble.isShown, "closing begins a fade")
        }
        wait("the bubble fades out") { !bubble.isShown }
        check(!bubble.isShown && messages.with(two).count { it.new } == 1, "also what was only closed")
        arrive(two, "8", "Mute this conversation")
        wait("the notification to mute") { bubble.isShown && "Mute this conversation" in says() }
        choose("Mute for this session")
        wait("the muted notification closes") { !bubble.isShown }
        arrive(two, "9", "Quiet now")
        arrive(one, "10", "Still here")
        wait("the other PC still shows") { bubble.isShown && "Still here" in says() }
        check("Quiet now" !in says() && messages.with(two).count { it.new } == 3,
            "muting a conversation only hides its notifications")
        runOnMainSync(page::finish)
        wait("the end") { page.isDestroyed }
    }

    private fun microphone() {
        val page = nowhere()
        fun on(): Boolean { var on = false; runOnMainSync { on = page.button("Microphone").isSelected }; return on }
        page.press("Microphone")
        wait("Android's question") { uiAutomation.rootInActiveWindow?.findAccessibilityNodeInfosByText("While using the app")?.any { it.performAction(AccessibilityNodeInfo.ACTION_CLICK) } == true }
        wait("the microphone") { on() }
        check(true, "the microphone is on once Android has a yes")
        page.press("Microphone")
        check(!on(), "and off again")
        page.press("Microphone")
        check(on(), "and on without another question")
        runOnMainSync(page::finish)
        wait("the end") { page.isDestroyed }
    }

    private fun copies(address: String) {
        var breaks = false
        fun connect() = address.split(':').let { (host, port) ->
            object : Socket(host, port.toInt()) {
                override fun getOutputStream() = object : FilterOutputStream(super.getOutputStream()) {
                    override fun write(data: ByteArray, from: Int, size: Int) {
                        if (breaks && size > 1_000_000) {
                            breaks = false
                            out.write(data, from, 1_000_000)
                            close()
                        }
                        out.write(data, from, size)
                    }
                }
            }
        }
        /** Someone at the PC does this. */
        fun there(order: String) = connect().use {
            it.outputStream.write("${JSONObject().put("do", order)}\n".toByteArray())
            JSONObject(it.inputStream.bufferedReader().readLine())
        }
        // Android only shows the clipboard to an app in front.
        val page = startActivitySync(Intent(targetContext, Main::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        wait("the page") { page.hasWindowFocus() }
        val board = targetContext.getSystemService(ClipboardManager::class.java)
        val secret = PersistableBundle().apply { putBoolean(ClipDescription.EXTRA_IS_SENSITIVE, true) }
        fun copy(text: String, extras: PersistableBundle? = null) = board.setPrimaryClip(ClipData.newPlainText("", text).apply { extras?.let { description.extras = it } })
        fun here() = board.primaryClip?.getItemAt(0)?.text?.toString()
        val (me, pc) = "A".repeat(64) to "B".repeat(64)

        there("copy before")
        copy("one\ntwo ü 📱")
        var opened = 0
        val clipboard = Clipboard(targetContext, me, pc) { opened++; connect() }
        SystemClock.sleep(3000)
        check(there("read").getString("text") == "before", "nothing leaves the phone before the user is in the picture")
        clipboard.here = true
        wait("a text on the PC") { there("read").getString("text") == "one\r\ntwo ü 📱" }
        check(!there("read").getBoolean("secret"), "a text goes along into the stream")
        there("copy from-there")
        wait("a text on the phone") { here() == "from-there" }
        check(board.primaryClipDescription?.extras?.getBoolean(ClipDescription.EXTRA_IS_SENSITIVE) == false, "and what is copied there comes back")

        there("copy-picture")
        wait("a picture on the phone") { board.primaryClipDescription?.hasMimeType("image/png") == true }
        val picture = targetContext.contentResolver.openInputStream(board.primaryClip!!.getItemAt(0).uri)!!.use(BitmapFactory::decodeStream)
        fun pixels(picture: Bitmap) = List(picture.width * picture.height) { picture.getPixel(it % picture.width, it / picture.width) and 0xffffff }
        check(pixels(picture) == listOf(0xff0000, 0x00ff00, 0x0000ff, 0xffffff), "a picture comes over as it is")
        val mine = Bitmap.createBitmap(intArrayOf(0xff123456.toInt(), 0xff0000ff.toInt(), 0xffabcdef.toInt(), 0, 0xff00ff00.toInt(), 0xffff0000.toInt()), 3, 2, Bitmap.Config.ARGB_8888)
        fun copy(picture: Bitmap) {
            val file = File(targetContext.cacheDir, "copies/test.png").apply { parentFile!!.mkdirs(); outputStream().use { picture.compress(Bitmap.CompressFormat.PNG, 100, it) } }
            board.setPrimaryClip(ClipData.newUri(targetContext.contentResolver, "", FileProvider.getUriForFile(targetContext, "${targetContext.packageName}.copies", file)))
        }
        copy(mine)
        fun drawn() = there("read").getJSONArray("pixels").let { all -> List(all.length(), all::getInt) }
        wait("a picture on the PC") { drawn() == listOf(0x123456, 0x0000ff, 0xabcdef, 0xffffff, 0x00ff00, 0xff0000) }
        check(true, "and the other way, on white where it is transparent")

        there("copy password more")
        wait("a password on the phone") { here() == "password" }
        check(board.primaryClipDescription!!.extras!!.getBoolean(ClipDescription.EXTRA_IS_SENSITIVE), "Android hides a password from the PC")
        there("clear")
        wait("an empty clipboard") { !board.hasPrimaryClip() }
        copy("secret", secret)
        wait("a password on the PC") { there("read").run { getString("text") == "secret" && getBoolean("secret") } }
        board.clearPrimaryClip()
        wait("an empty clipboard on the PC") { there("read").getString("text").isEmpty() }
        check(true, "a password that is cleared on one side is gone on the other one, too")

        there("cut")
        copy("after the break")
        wait("the next connection") { there("read").getString("text") == "after the break" }
        breaks = true
        copy(Bitmap.createBitmap(2000, 1500, Bitmap.Config.ARGB_8888).apply { eraseColor(0xff112233.toInt()) })
        wait("a picture after the break") { drawn().run { isNotEmpty() && all { it == 0x112233 } } }
        val before = opened
        there("nonsense")
        wait("another connection") { opened > before }
        there("copy still-there")
        wait("a text after nonsense") { here() == "still-there" }
        check(true, "it goes on after a broken connection and after nonsense")
        there("copy-long")
        SystemClock.sleep(3000)
        copy("a short one")
        wait("a short text") { there("read").getString("text") == "a short one" }
        check(true, "a text that is too long for Android does no harm")
        there("copy-files C:\\Windows\\win.ini")
        SystemClock.sleep(5000)
        check(here() == "a short one" && there("read").getString("text").isEmpty(), "files stay on the PC, and the phone doesn't replace them")

        clipboard.here = false
        SystemClock.sleep(500)
        copy("private")
        there("copy unseen")
        SystemClock.sleep(3000)
        check(here() == "private" && there("read").getString("text") == "unseen", "both keep to themselves while the user is somewhere else")
        copy("secret again", secret)
        clipboard.here = true
        wait("a password on the PC") { there("read").getString("text") == "secret again" }
        clipboard.end()
        wait("the end") { there("read").getString("text").isEmpty() }
        check(here() == "secret again", "a password leaves the PC with the phone")
        there("copy later")
        SystemClock.sleep(3000)
        check(here() == "secret again", "and then it is over")

        fun again() = Clipboard(targetContext, me, pc, ::connect).apply { here = true }
        copy("an old one")
        val second = again()
        wait("a text in the second stream") { there("read").getString("text") == "an old one" }
        second.end()
        SystemClock.sleep(3000)
        there("copy a-newer-one")
        val third = again()
        wait("the newer text") { here() == "a-newer-one" }
        check(there("read").getString("text") == "a-newer-one", "the next stream doesn't bring back what is older")
        third.end()
        board.clearPrimaryClip()
        runOnMainSync(page::finish)
    }

    private fun stream(name: String) {
        val page = open(name)
        fun press(button: String) = page.press(button)
        val picture = page.findViewById<View>(R.id.surfaceView)
        fun place() = IntArray(2).also(picture::getLocationOnScreen).let { Offset(it[0].toFloat(), it[1].toFloat()) }
        val middle = place() + Offset(picture.width / 2f, picture.height / 2f)
        val far = picture.height * 0.25f
        fun say(what: String) { SystemClock.sleep(500); report.append("SENT $what\n") }

        fingers(middle, Offset(far, far)); say("the mouse moves right and down")
        fingers(middle, Offset(0f, -far), 2); say("scrolled down")
        fingers(middle, Offset(0f, -far), 3); say("Win+Tab")
        fingers(middle, Offset(0f, far), 3); say("Win+D")
        fingers(middle, Offset(far, 0f), 3); say("Alt+Tab")
        check(picture.scaleX == 1f, "none of these change the picture")

        press("Trackpad")
        /** Taps a spot of the picture and says where the PC should notice it. */
        fun tap(at: Offset) {
            fingers(at, Offset.Zero)
            val spot = at - place()
            say("a click at %.3f %.3f".format(java.util.Locale.ROOT, spot.x / picture.width / picture.scaleX, spot.y / picture.height / picture.scaleY))
        }
        tap(middle - Offset(far, far))
        fingers(middle, Offset(far, 0f), 2, apart = true)
        SystemClock.sleep(300)
        check(picture.scaleX > 1.5f && place().run { x <= middle.x - picture.width / 2 && y <= middle.y - picture.height / 2 }, "two fingers look closer, and the picture still fills its place")
        tap(middle - Offset(far, far))
        press("Finger")
        sendStringSync("hi"); say("hi")
        fingers(middle, Offset(-far, 0f), 2, apart = true)
        SystemClock.sleep(300)
        check(picture.scaleX == 1f && picture.translationX == 0f, "and all of it again")
        val upright = page.resources.configuration.orientation == android.content.res.Configuration.ORIENTATION_PORTRAIT
        val edge = if (upright) Offset(middle.x, place().y + picture.height) else Offset(place().x, middle.y)
        fingers(edge, Offset(60f, 0f), 2, apart = true, row = if (upright) Offset(0f, 1f) else Offset(1f, 0f))
        SystemClock.sleep(300)
        check(picture.scaleX > 1.1f, "also with one finger next to the picture")
        press("Leave")
        wait("the end") { page.isDestroyed }
        check(Stream.problem == null, "the button leaves without a complaint")
    }

    private fun wait(what: String, ready: () -> Boolean) {
        val until = SystemClock.uptimeMillis() + 20000
        while (!ready()) if (SystemClock.uptimeMillis() > until) throw AssertionError("Waited too long for $what. ${Stream.problem}") else SystemClock.sleep(100)
    }

    private fun node(view: AccessibilityNodeInfo?, label: String): AccessibilityNodeInfo? = when {
        view == null -> null
        view.text?.toString() == label || view.contentDescription?.toString() == label -> view
        else -> (0 until view.childCount).firstNotNullOfOrNull { node(view.getChild(it), label) }
    }

    private fun press(view: AccessibilityNodeInfo?): Boolean = when {
        view == null -> false
        view.isClickable -> view.performAction(AccessibilityNodeInfo.ACTION_CLICK)
        else -> press(view.parent)
    }

    private fun tile(node: AccessibilityNodeInfo?, name: String): AccessibilityNodeInfo? = when {
        node == null -> null
        node.actionList.any { it.label == "Open $name" } -> node
        else -> (0 until node.childCount).firstNotNullOfOrNull { tile(node.getChild(it), name) }
    }

    /** One to three fingers in a row around this spot go this far together, or two of them apart: beginning close to each other, or ending there with a way to the left. */
    private fun fingers(at: Offset, by: Offset, count: Int = 1, apart: Boolean = false, row: Offset = Offset(1f, 0f)) {
        val gap = 40 * targetContext.resources.displayMetrics.density
        val began = SystemClock.uptimeMillis()
        fun touch(action: Int, down: Int, part: Float) {
            val spots = Array(down) { i ->
                val side = (i - (count - 1) / 2f) * 2
                val spot = if (!apart) at + row * (side * gap) + by * part else at + row * (side * (gap + if (by.x > 0) by.x * part else -by.x * (1 - part)))
                MotionEvent.PointerCoords().apply { x = spot.x; y = spot.y; pressure = 1f; size = 1f }
            }
            val names = Array(down) { i -> MotionEvent.PointerProperties().apply { id = i; toolType = MotionEvent.TOOL_TYPE_FINGER } }
            sendPointerSync(MotionEvent.obtain(began, SystemClock.uptimeMillis(), action, down, names, spots, 0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, 0))
        }
        touch(MotionEvent.ACTION_DOWN, 1, 0f)
        for (i in 1 until count) touch(MotionEvent.ACTION_POINTER_DOWN or (i shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), i + 1, 0f)
        if (by != Offset.Zero) for (step in 1..15) { SystemClock.sleep(12); touch(MotionEvent.ACTION_MOVE, count, step / 15f) }
        for (i in count - 1 downTo 1) touch(MotionEvent.ACTION_POINTER_UP or (i shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), i + 1, 1f)
        touch(MotionEvent.ACTION_UP, 1, 1f)
    }
}
