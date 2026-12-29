package chubby.phone

import android.content.Context
import android.content.SharedPreferences
import android.graphics.Typeface
import android.hardware.display.DisplayManager
import android.preference.PreferenceManager
import android.view.Display
import android.view.View
import android.widget.LinearLayout
import android.widget.TextView
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import kotlin.math.roundToInt

/** Something about the picture of every stream, under the name Moonlight reads it by. Moonlight finds the bitrate that fits. */
class Choice(val title: String, val key: String, val options: Map<String, String>, private val usual: String) {
    val quick get() = key == RESOLUTION || key == FRAME_RATE
    fun of(settings: SharedPreferences) = settings.getString(key, null)?.takeIf(options::containsValue) ?: usual
}

/** Where Moonlight reads its settings from. */
@Suppress("DEPRECATION")
fun settingsOf(context: Context): SharedPreferences = PreferenceManager.getDefaultSharedPreferences(context)

const val RESOLUTION = "list_resolution"
const val FRAME_RATE = "list_fps"

/** More pictures than this screen can show would only cost power. */
fun choicesOn(context: Context): List<Choice> {
    val screen = context.getSystemService(DisplayManager::class.java).getDisplay(Display.DEFAULT_DISPLAY).supportedModes.maxOf { it.refreshRate }.roundToInt().coerceIn(60, 120)
    return listOf(
        Choice("Resolution", RESOLUTION, mapOf("720p" to "1280x720", "1080p" to "1920x1080", "1440p" to "2560x1440", "4K" to "3840x2160"), "1920x1080"),
        Choice("Frame rate", FRAME_RATE, setOf(30, 60, screen).associate { "$it FPS" to "$it" }, "$screen"),
        Choice("Frame pacing", "frame_pacing", mapOf("Fastest" to "latency", "Balanced" to "balanced", "Cap FPS" to "cap-fps", "Smooth" to "smoothness"), "latency"),
        Choice("Video codec", "video_format", mapOf("Auto" to "auto", "H.264" to "neverh265", "HEVC" to "forceh265", "AV1" to "forceav1"), "auto"))
}

/** The launcher and Settings edit the same phone defaults. */
class StreamDefaults(context: Context) {
    private val settings = settingsOf(context)
    val choices = choicesOn(context)
    val quick = choices.filter { it.quick }
    private val values = mutableStateMapOf<String, String>().apply {
        for (choice in choices) put(choice.key, choice.of(settings))
    }
    val summary get() = quick.joinToString(" · ") { choice ->
        choice.options.entries.first { it.value == value(choice) }.key
    }
    fun value(choice: Choice) = values.getValue(choice.key)
    fun choose(choice: Choice, value: String) {
        if (value !in choice.options.values || value == values[choice.key]) return
        values[choice.key] = value
        settings.edit().putString(choice.key, value).apply()
    }
}

@Composable
fun StreamDefaults.Controls(quickOnly: Boolean = false) {
    for (choice in if (quickOnly) quick else choices) {
        Words(choice.title, weight = 600)
        OneOf(choice.options, value(choice)) { choose(choice, it) }
    }
}

@Composable
private fun BubblePreview(skin: BubbleStyle) {
    AndroidView(modifier = Modifier.width(264.dp), factory = { context ->
        LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS
        }
    }, update = { preview ->
        val dp = preview.resources.displayMetrics.density
        val side = (12 * dp).toInt()
        preview.removeAllViews()
        preview.background = skin.surface(dp)
        preview.setPadding(side, (9 * dp).toInt(), side + (skin.tail * dp).toInt(), (11 * dp).toInt())
        preview.addView(TextView(preview.context).apply {
            text = "Studio"
            textSize = 13f
            typeface = Typeface.DEFAULT_BOLD
            setTextColor(skin.headerInk)
            background = skin.titleBar(dp)
            val pad = if (background == null) 0 else (6 * dp).toInt()
            setPadding(pad, pad, pad, pad)
        }, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT))
        preview.addView(TextView(preview.context).apply {
            text = "Dinner is ready."
            textSize = 14f
            setTextColor(skin.ink)
            setPadding(0, (5 * dp).toInt(), 0, 0)
        })
    })
}

@Composable
private fun SharedPreferences.Toggle(title: String, key: String, usual: Boolean, hint: String? = null) {
    var on by remember(key) { mutableStateOf(getBoolean(key, usual)) }
    CheckRow(title, on, hint = hint) {
        on = it
        edit().putBoolean(key, it).apply()
    }
}

@Composable
fun Settings(house: House, back: () -> Unit) {
    var leaving by rememberSaveable { mutableStateOf(false) }
    if (leaving) return Page {
        BackHandler { leaving = false }
        Words("Leave your Hive?", size = 26, weight = 700)
        Words("This phone forgets your PCs. To come back it has to scan a code again. Remove “${house.name}” under “My Hive” on a PC as well.", color = Soft)
        Action("Leave", primary = true) { leaving = false; house.leave() }
        Action("Stay") { leaving = false }
    }
    var licenses by rememberSaveable { mutableStateOf(false) }
    if (licenses) return Licenses { licenses = false }
    val context = LocalContext.current
    val settings = remember { settingsOf(context) }
    Box(Modifier.fillMaxSize().safeDrawingPadding(), Alignment.TopCenter) {
        Column(Modifier.widthIn(max = 480.dp).verticalScroll(rememberScrollState()).padding(horizontal = 18.dp), Arrangement.spacedBy(9.dp)) {
            Top("Settings", back)
            Words("Stream defaults", size = 20, weight = 700)
            Words("Resolution changes the picture on this phone. Only a virtual display also resizes the desktop.", size = 14, color = Soft)
            remember { StreamDefaults(context) }.Controls()
            Words("Messages", Modifier.padding(top = 14.dp), size = 20, weight = 700)
            settings.Toggle("Automatically preview other websites", Web.key, false,
                "YouTube previews load automatically. Other sites can see your IP when previews load.")
            settings.Toggle("Message notifications", MessageNotifications.GLOBAL_KEY, true)
            var bubble by remember { mutableStateOf(MessageNotifications.globalStyle(context)) }
            Words("Bubble style", weight = 600)
            OneOf(BubbleStyle.entries.associate { it.title to it.name }, bubble.name) {
                bubble = BubbleStyle.valueOf(it)
                settings.edit().putString(MessageNotifications.GLOBAL_STYLE_KEY, it).apply()
            }
            BubblePreview(bubble)
            Words("Input and sharing", Modifier.padding(top = 14.dp), size = 20, weight = 700)
            settings.Toggle("Share clipboard", "share_clipboard", true, "Sync copied text and images with the PC during a stream.")
            settings.Toggle("On-screen controller", "checkbox_show_onscreen_controls", false)
            settings.Toggle("Multiple controllers", "checkbox_multi_controller", true)
            settings.Toggle("Controller touchpad as mouse", "checkbox_gamepad_touchpad_as_mouse", false)
            Words("The microphone starts muted. Turn it on in the stream toolbar.", size = 14, color = Soft)
            Action("Licenses", Modifier.padding(top = 18.dp)) { licenses = true }
            Action("Leave this Hive", Modifier.padding(bottom = 18.dp)) { leaving = true }
        }
    }
}
