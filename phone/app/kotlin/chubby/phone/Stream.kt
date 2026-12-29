package chubby.phone

import android.Manifest
import android.content.Context
import android.content.Intent
import android.content.pm.ActivityInfo
import android.content.pm.PackageManager
import android.content.res.Configuration
import android.graphics.Matrix
import android.os.Bundle
import android.view.Gravity
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.SurfaceView
import android.view.View
import android.view.ViewGroup
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.FrameLayout
import android.widget.Toast
import androidx.compose.ui.geometry.Offset
import chubby.hive.Clipboard
import chubby.hive.Computer
import chubby.hive.Microphone
import chubby.hive.Phone
import chubby.hive.VirtualDisplay
import chubby.hive.digest
import com.limelight.Game
import com.limelight.R
import com.limelight.binding.PlatformBinding
import com.limelight.binding.input.touch.AbsoluteTouchContext
import com.limelight.binding.input.touch.RelativeTouchContext
import com.limelight.binding.input.touch.TouchContext
import com.limelight.nvstream.NvConnection
import com.limelight.nvstream.http.ComputerDetails
import com.limelight.nvstream.http.NvHTTP
import com.limelight.nvstream.jni.MoonBridge
import com.limelight.preferences.PreferenceConfiguration
import java.io.File
import java.io.IOException
import java.security.cert.CertificateFactory
import java.security.cert.X509Certificate
import kotlin.concurrent.thread

/**
 * The screen of a PC. The picture, sound and input are Moonlight's page as it is. This keeps the PC in touch, adds a few gestures and buttons, and says what happened at the end.
 * Held upright, the picture is at the top and everything below it is a trackpad.
 */
class Stream : Game() {
    @Volatile private var over = false
    private val picture by lazy { findViewById<View>(R.id.surfaceView) }
    private val gestures by lazy { Gestures(24 * resources.displayMetrics.density, ::look, ::slide) }
    private var zoom = 1f
    private var shift = Offset.Zero
    private val pc by lazy { intent.run { Computer(getStringExtra(EXTRA_PC_UUID)!!, getStringExtra(EXTRA_PC_NAME)!!, getStringExtra(EXTRA_HOST)!!, getIntExtra(HIVE_PORT, 0)) } }
    private val labels by lazy { ActivityLabels(this, picture) }
    private val strip by lazy { Strip(this, !fieldOf<PreferenceConfiguration>("prefConfig").touchscreenTrackpad, ::touch, ::speak, { picture.requestFocus(); toggleKeyboard() }, { press(KeyEvent.KEYCODE_CTRL_LEFT, KeyEvent.KEYCODE_V) }, ::finish) }
    private var microphone: Microphone? = null
    private var clipboard: Clipboard? = null
    private var asked = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // Otherwise a gesture across the edge of the picture would arrive in two halves.
        (picture.parent as ViewGroup).isMotionEventSplittingEnabled = false
        addContentView(labels, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        addContentView(strip, FrameLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT, Gravity.END or Gravity.CENTER_VERTICAL).apply { marginEnd = (6 * resources.displayMetrics.density).toInt() })
        val messages = House.messagesOf(applicationContext)
        val bubble = Bubble(this, messages, { House.phoneOf(applicationContext).computers }) { picture.requestFocus() }
        addContentView(bubble, FrameLayout.LayoutParams((248 * resources.displayMetrics.density).toInt(), WRAP_CONTENT, Gravity.END).apply { marginEnd = (54 * resources.displayMetrics.density).toInt() })
        strip.addOnLayoutChangeListener { _, _, top, _, _, _, _, _, _ -> bubble.y = top.toFloat() }
        val heard = { runOnUiThread { if (!over) bubble.look() } }
        messages.listeners += heard
        arrange()
        val fingerprint = intent.getStringExtra(FINGERPRINT)!!
        thread {
            val phone = House.phoneOf(applicationContext)
            while (!over) {
                Thread.sleep(1800)
                if (over) break
                runCatching {
                    phone.activity(pc, fingerprint, { !over }) { mouse, x, y, typing ->
                        runOnUiThread { if (!over) labels.show(mouse, x, y, typing) }
                    }
                }
                runOnUiThread { labels.show("", 0, 0, "") }
            }
        }
        thread {
            val phone = House.phoneOf(applicationContext)
            runOnUiThread { if (!over && settingsOf(this).getBoolean("share_clipboard", true)) clipboard = Clipboard(applicationContext, phone.id, pc.id) { phone.door(pc, "Copy and paste") }.apply { here = hasWindowFocus() } }
            var missed = 0
            while (true) {
                Thread.sleep(1000)
                if (over) break
                // One lost answer is no reason to stop, a no is.
                val stays = try { phone.stay(pc, fingerprint).also { missed = 0 } } catch (error: Exception) { ++missed < 3 }
                if (!stays) end(if (missed > 0) "The connection to ${pc.name} was lost." else "${pc.name} ended the stream.")
            }
            phone.close(pc, fingerprint)
        }
        // Messages also come from PCs that are switched on during the stream.
        thread {
            val phone = House.phoneOf(applicationContext)
            for (second in generateSequence(0) { it + 1 }.takeWhile { !over }) {
                if (second % 10 == 0) {
                    runCatching { phone.lookAround() }
                    messages.touch(phone.computers.filter { it.online })
                }
                Thread.sleep(1000)
            }
            messages.listeners -= heard
            messages.touch(emptyList())
        }
    }

    override fun onStop() {
        super.onStop()
        over = true
        microphone?.end()
        clipboard?.end()
    }

    override fun onWindowFocusChanged(now: Boolean) {
        super.onWindowFocusChanged(now)
        clipboard?.here = now
    }

    // Android only tells pages with a history what the user has answered.
    override fun onResume() {
        super.onResume()
        if (!asked) return
        asked = false
        if (maySpeak()) speak() else Toast.makeText(this, "ChubbyLight may not use the microphone.", Toast.LENGTH_LONG).show()
    }

    private fun maySpeak() = checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED

    /** Lets the PC hear this phone, or no longer. Every stream begins without. */
    private fun speak() {
        if (over) return
        val before = microphone
        if (before == null && !maySpeak()) {
            asked = true
            return requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), 0)
        }
        before?.end()
        microphone = if (before != null) null else Microphone({ House.phoneOf(applicationContext).door(pc, "Microphone") }) { source ->
            runOnUiThread {
                if (over || microphone !== source) return@runOnUiThread
                microphone = null
                strip.speaks = false
                Toast.makeText(this, "${pc.name} doesn’t take a microphone.", Toast.LENGTH_LONG).show()
            }
        }
        strip.speaks = microphone != null
    }

    // Moonlight would hold the phone sideways.
    override fun setRequestedOrientation(orientation: Int) = super.setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_FULL_SENSOR)

    override fun onConfigurationChanged(now: Configuration) {
        super.onConfigurationChanged(now)
        look(0f, Offset.Zero, Offset.Zero)
        arrange()
    }

    private fun arrange() {
        val upright = resources.configuration.orientation == Configuration.ORIENTATION_PORTRAIT
        picture.layoutParams = (picture.layoutParams as FrameLayout.LayoutParams).apply {
            gravity = if (upright) Gravity.TOP or Gravity.CENTER_HORIZONTAL else Gravity.CENTER
            topMargin = if (upright) (40 * resources.displayMetrics.density).toInt() else 0  // Below the camera.
        }
    }

    override fun onTouch(view: View, event: MotionEvent): Boolean {
        if (event.getToolType(0) != MotionEvent.TOOL_TYPE_FINGER || !event.isFromSource(InputDevice.SOURCE_TOUCHSCREEN)) return super.onTouch(view, event)
        // What is typed from here on is for the PC, no longer for someone who wrote a message.
        if (event.actionMasked == MotionEvent.ACTION_DOWN) picture.requestFocus()
        val before = gestures.taken
        val gone = event.actionMasked == MotionEvent.ACTION_UP || event.actionMasked == MotionEvent.ACTION_CANCEL
        val leaving = if (event.actionMasked == MotionEvent.ACTION_POINTER_UP) event.actionIndex else -1
        gestures.feed(if (gone) emptyList() else (0 until event.pointerCount).filter { it != leaving }.map { Offset(event.getRawX(it), event.getRawY(it)) })
        if (before) return true
        // Moonlight knows where the picture is, but not how close. Of a gesture it has already seen the beginning.
        if (!gestures.taken && (view === picture || zoom == 1f)) return super.onTouch(view, event)
        val copy = MotionEvent.obtain(event)
        try {
            if (view !== picture) copy.transform(Matrix().apply { setScale(1 / zoom, 1 / zoom, picture.x, picture.y) })
            if (gestures.taken) copy.action = MotionEvent.ACTION_CANCEL
            return super.onTouch(view, copy)
        } finally {
            copy.recycle()
        }
    }

    /** Closer or further away. The spot under the fingers stays under them, and the picture never leaves its place. Nothing means as it was. */
    private fun look(factor: Float, at: Offset, moved: Offset) {
        val page = IntArray(2).also((picture.parent as View)::getLocationOnScreen)
        val here = at - Offset((page[0] + picture.left).toFloat(), (page[1] + picture.top).toFloat())
        val next = (zoom * factor).coerceIn(1f, 6f)
        shift = here - (here - shift) * (next / zoom) + moved
        zoom = next
        shift = Offset(shift.x.coerceIn(picture.width * (1 - zoom), 0f), shift.y.coerceIn(picture.height * (1 - zoom), 0f))
        picture.apply { pivotX = 0f; pivotY = 0f; scaleX = zoom; scaleY = zoom; translationX = shift.x; translationY = shift.y }
        labels.invalidate()
    }

    private fun slide(way: Gestures.Slide) = when (way) {
        Gestures.Slide.UP -> press(KeyEvent.KEYCODE_META_LEFT, KeyEvent.KEYCODE_TAB)
        Gestures.Slide.DOWN -> press(KeyEvent.KEYCODE_META_LEFT, KeyEvent.KEYCODE_D)
        Gestures.Slide.LEFT, Gestures.Slide.RIGHT -> press(KeyEvent.KEYCODE_ALT_LEFT, KeyEvent.KEYCODE_TAB)
    }

    private fun press(vararg keys: Int) {
        for (key in keys) keyboardEvent(true, key.toShort())
        for (key in keys.reversed()) keyboardEvent(false, key.toShort())
    }

    /** A finger is the mouse itself, or moves it like on a trackpad. Moonlight decides that once for each stream, in fields it keeps to itself. */
    private fun touch(direct: Boolean) {
        val settings = fieldOf<PreferenceConfiguration>("prefConfig").apply { touchscreenTrackpad = !direct }
        val connection = fieldOf<NvConnection>("conn")
        val fingers = fieldOf<Array<TouchContext>>("touchContextMap")
        for (i in fingers.indices) {
            fingers[i].cancelTouch()
            fingers[i] = if (direct) AbsoluteTouchContext(connection, i, picture) else RelativeTouchContext(connection, i, 1280, 720, picture, settings)
        }
        settingsOf(this).edit().putBoolean("checkbox_touchscreen_trackpad", !direct).apply()
    }

    @Suppress("UNCHECKED_CAST")
    private fun <T> fieldOf(name: String) = Game::class.java.getDeclaredField(name).apply { isAccessible = true }.get(this) as T

    private fun end(why: String?) = runOnUiThread {
        if (!over) problem = why
        over = true
        finish()
    }

    // Whoever leaves at this very moment would leave Moonlight connected, and it only connects once at a time.
    override fun connectionStarted() {
        super.connectionStarted()
        runOnUiThread { if (over) surfaceDestroyed(findViewById<SurfaceView>(R.id.surfaceView).holder) }
    }

    // Moonlight would explain these in windows of its own, and ask a server on the internet about the connection.
    override fun connectionTerminated(errorCode: Int) { end(if (errorCode == MoonBridge.ML_ERROR_GRACEFUL_TERMINATION) null else "The connection was lost ($errorCode).") }
    override fun stageFailed(stage: String?, portFlags: Int, errorCode: Int) { end("The picture didn’t start ($stage, $errorCode).") }
    override fun displayMessage(message: String?) { /* Something for programmers. A failed stage always follows. */ }

    companion object {
        private const val HIVE_PORT = "HivePort"
        private const val FINGERPRINT = "Fingerprint"

        /** Why the last stream ended, if there is something to say. */
        @Volatile var problem: String? = null

        /** The page with the picture of this PC, to be started within some seconds. */
        fun open(app: Context, phone: Phone, pc: Computer, monitor: String? = null, virtual: Boolean = false, answer: (String, Boolean) -> String?): Intent {
            // Moonlight gets a key for this one stream, never the one of this phone.
            for (old in listOf("client.crt", "client.key")) File(app.filesDir, old).delete()
            val key = PlatformBinding.getCryptoProvider(app)
            val fingerprint = digest(key.clientCertificate.encoded)
            val settings = settingsOf(app)
            val choices = choicesOn(app).associate { it.key to it.of(settings) }
            fun display(): VirtualDisplay {
                val (width, height) = choices.getValue(RESOLUTION).split('x').map(String::toInt)
                return VirtualDisplay(width, height, choices.getValue(FRAME_RATE).toInt())
            }
            val picture = phone.open(pc, fingerprint, monitor, if (virtual) display() else null,
                fallback = if (pc.sharing && monitor == null && !virtual) display() else null, answer = answer)
            try {
                val certificate = CertificateFactory.getInstance("X.509").generateCertificate(picture.certificate.byteInputStream()) as X509Certificate
                // A PC only answers with encryption, see core/display_target.h. Moonlight would first wait a second for its other port.
                val port = picture.port - 5
                val desktop = NvHTTP(ComputerDetails.AddressTuple(picture.address, port), port, "", certificate, key).getAppByName("Desktop") ?: throw IOException("No desktop")
                settings.edit().putBoolean("checkbox_disable_warnings", true).apply { choices.forEach { (key, value) -> putString(key, value) } }.commit()
                return Intent(app, Stream::class.java)
                    .putExtra(EXTRA_HOST, picture.address).putExtra(EXTRA_PORT, port).putExtra(EXTRA_HTTPS_PORT, port)
                    .putExtra(EXTRA_APP_NAME, desktop.appName).putExtra(EXTRA_APP_ID, desktop.appId).putExtra(EXTRA_UNIQUEID, "")
                    .putExtra(EXTRA_PC_UUID, pc.id).putExtra(EXTRA_PC_NAME, pc.name).putExtra(EXTRA_SERVER_CERT, certificate.encoded)
                    .putExtra(HIVE_PORT, pc.port).putExtra(FINGERPRINT, fingerprint)
            } catch (error: Exception) {
                phone.close(pc, fingerprint)
                throw error
            }
        }
    }
}
