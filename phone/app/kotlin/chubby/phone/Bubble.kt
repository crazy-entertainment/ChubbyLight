package chubby.phone

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.graphics.Canvas
import android.graphics.ColorFilter
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PixelFormat
import android.graphics.Typeface
import android.graphics.drawable.Drawable
import android.graphics.drawable.GradientDrawable
import android.os.SystemClock
import android.text.InputFilter
import android.text.InputType
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.widget.EditText
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.ScrollView
import android.widget.TextView
import chubby.hive.Computer
import chubby.hive.Message
import chubby.hive.Messages
import com.limelight.R

private fun opaque(rgb: Int) = 0xff000000.toInt() or rgb

enum class BubbleStyle(val title: String, fill: Int, edge: Int, ink: Int, muted: Int, files: Int, input: Int, inputEdge: Int) {
    CLASSIC("Classic", 0xffffe1, 0x000000, 0x000000, 0x625946, 0xeeebd2, 0xffffff, 0x7f9db9),
    MODERN("Modern", 0x181921, 0x393945, 0xf8f7ff, 0xc9bcff, 0x282736, 0x282933, 0x444452),
    WINDOWS_XP("Windows XP", 0xfff6db, 0x134bb4, 0x161220, 0x514735, 0xf0e6cc, 0xffffff, 0x5a90e6);

    val fill = opaque(fill)
    val edge = opaque(edge)
    val ink = opaque(ink)
    val muted = opaque(muted)
    val files = opaque(files)
    val input = opaque(input)
    val inputEdge = opaque(inputEdge)
    val tail get() = if (this == MODERN) 0 else 16
    val headerInk get() = if (this == WINDOWS_XP) opaque(0xffffff) else ink
    val actionInk get() = if (this == WINDOWS_XP) headerInk else muted

    fun surface(dp: Float): Drawable = BubbleShape(this, dp)

    fun titleBar(dp: Float): Drawable? = if (this == WINDOWS_XP) GradientDrawable(
        GradientDrawable.Orientation.TOP_BOTTOM, intArrayOf(opaque(0x4d9eff), opaque(0x1160de), opaque(0x083ca2))
    ).apply { cornerRadius = 5 * dp } else null
}

object MessageNotifications {
    const val GLOBAL_KEY = "message_notifications"
    const val GLOBAL_STYLE_KEY = "message_bubble_style"
    private enum class Choice { GLOBAL, ON, MUTED, SESSION }

    private val session = mutableSetOf<String>()
    private fun key(pc: Computer) = "mute_messages_${pc.id}"
    private fun styleKey(pc: Computer) = "${GLOBAL_STYLE_KEY}_${pc.id}"
    private fun global(context: Context) = settingsOf(context).getBoolean(GLOBAL_KEY, true)
    private fun savedStyle(context: Context, key: String): BubbleStyle? {
        val saved = settingsOf(context).getString(key, null)
        return BubbleStyle.entries.firstOrNull { it.name == saved }
    }

    fun globalStyle(context: Context) = savedStyle(context, GLOBAL_STYLE_KEY) ?: BubbleStyle.CLASSIC
    fun style(context: Context, pc: Computer) = savedStyle(context, styleKey(pc)) ?: globalStyle(context)
    private fun choice(context: Context, pc: Computer): Choice {
        if (pc.id in session) return Choice.SESSION
        val prefs = settingsOf(context)
        if (!prefs.contains(key(pc))) return Choice.GLOBAL
        return if (prefs.getBoolean(key(pc), false)) Choice.MUTED else Choice.ON
    }

    fun muted(context: Context, pc: Computer) = when (choice(context, pc)) {
        Choice.GLOBAL -> !global(context)
        Choice.ON -> false
        Choice.MUTED, Choice.SESSION -> true
    }

    fun label(context: Context, pc: Computer) = when (choice(context, pc)) {
        Choice.GLOBAL -> "Global"
        Choice.ON -> "On"
        Choice.MUTED -> "Muted"
        Choice.SESSION -> "Session mute"
    }

    fun choose(context: Context, pc: Computer, closed: () -> Unit): AlertDialog {
        val notices = radios(context, listOf("Use global (${if (global(context)) "On" else "Muted"})", "On", "Muted", "Mute for this session"), choice(context, pc).ordinal)
        val styles = radios(context, listOf("Use global (${globalStyle(context).title})") + BubbleStyle.entries.map { it.title },
            savedStyle(context, styleKey(pc))?.let { it.ordinal + 1 } ?: 0)
        val spacing = (20 * context.resources.displayMetrics.density).toInt()
        val content = ScrollView(context).apply {
            addView(LinearLayout(context).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(spacing, spacing / 2, spacing, spacing / 2)
                addView(notices)
                addView(TextView(context).apply {
                    text = "Bubble style"
                    typeface = Typeface.DEFAULT_BOLD
                    setPadding(0, spacing / 2, 0, 0)
                })
                addView(styles)
            })
        }
        return AlertDialog.Builder(context)
            .setTitle("Notifications from ${pc.name}")
            .setView(content)
            .setPositiveButton("Apply") { _, _ ->
                val change = Choice.entries[notices.selected()]
                val settings = settingsOf(context).edit()
                if (change == Choice.SESSION) session.add(pc.id) else {
                    session.remove(pc.id)
                    if (change == Choice.GLOBAL) settings.remove(key(pc)) else settings.putBoolean(key(pc), change == Choice.MUTED)
                }
                val skin = BubbleStyle.entries.getOrNull(styles.selected() - 1)
                if (skin == null) settings.remove(styleKey(pc)) else settings.putString(styleKey(pc), skin.name)
                settings.apply()
            }
            .setNegativeButton("Cancel", null)
            .setOnDismissListener { closed() }
            .show()
    }

    private fun radios(context: Context, choices: List<String>, checked: Int) = RadioGroup(context).apply {
        for (choice in choices) addView(RadioButton(context).apply { id = View.generateViewId(); text = choice })
        check(getChildAt(checked).id)
    }

    private fun RadioGroup.selected() = indexOfChild(findViewById<RadioButton>(checkedRadioButtonId))
}

/**
 * A message during a stream, in the same speech bubble as over the taskbar of a PC, see features/messenger/Messenger.qml. Here the flamingo says it. One PC at a time, so nobody
 * gets an answer meant for someone else. [done] is told when the keyboard is free again.
 */
class Bubble(page: Activity, private val messages: Messages, private val pcs: () -> List<Computer>, private val done: () -> Unit) : LinearLayout(page) {
    private val dp = resources.displayMetrics.density
    /** What was there before the stream waits on the pages of the app. */
    private val shown = messages.all.values.flatten().mapTo(HashSet()) { it.id }
    private var speaker: Computer? = null
    private var first = ""
    private var said = emptyList<Message>()
    private var fade: Runnable? = null
    private var resize: Runnable? = null
    private var closing = false
    private var options: AlertDialog? = null
    private var skin = BubbleStyle.CLASSIC
    private val header = LinearLayout(page).apply { gravity = Gravity.CENTER_VERTICAL }
    private val name = words(13f).apply { typeface = Typeface.DEFAULT_BOLD; isSingleLine = true; ellipsize = TextUtils.TruncateAt.END }
    private val gear = ImageView(page).apply {
        setImageResource(R.drawable.place_settings)
        contentDescription = "Message notifications"
        pixels(10).let { setPadding(it, it, it, it) }
        setOnClickListener { notifications() }
    }
    private val dismiss = words(15f).apply {
        text = "✕"
        contentDescription = "Close"
        gravity = Gravity.CENTER
        setOnClickListener { close() }
    }
    private val lines = LinearLayout(page).apply { orientation = VERTICAL }
    private val reply = EditText(page).apply {
        hint = "Reply"
        textSize = 15f
        inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_CAP_SENTENCES
        imeOptions = EditorInfo.IME_ACTION_SEND
        filters = arrayOf(InputFilter.LengthFilter(1300))
        setOnEditorActionListener { _, _, _ -> answer(); true }
    }
    private val send = words(20f).apply {
        text = "↑"; contentDescription = "Send reply"
        setTextColor(opaque(0x211837))
        gravity = Gravity.CENTER
        background = GradientDrawable().apply { shape = GradientDrawable.OVAL; setColor(opaque(0xbfafff)) }
        setOnClickListener { answer() }
    }
    private val leave: Runnable = Runnable { if (reply.hasFocus() || reply.length() > 0) stay() else close() }

    init {
        orientation = VERTICAL
        visibility = GONE
        isClickable = true  // Nothing goes through it to the PC.
        addView(header.apply {
            addView(ImageView(page).apply { setImageResource(R.drawable.flamingo) }, LayoutParams((13 * dp).toInt(), (18 * dp).toInt()).apply { marginEnd = (6 * dp).toInt() })
            addView(name, LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f))
            addView(gear, LayoutParams(pixels(40), pixels(40)))
            addView(dismiss, LayoutParams(pixels(36), pixels(40)))
        })
        addView(lines, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT).apply { topMargin = (3 * dp).toInt(); bottomMargin = (8 * dp).toInt() })
        addView(LinearLayout(page).apply {
            gravity = Gravity.CENTER_VERTICAL
            addView(reply, LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f))
            addView(send, LayoutParams(pixels(36), pixels(36)).apply { marginStart = pixels(6) })
        })
        applySkin(skin)
    }

    /** Something has changed about the messages. */
    fun look() {
        if (closing) {
            val from = speaker ?: return
            if (MessageNotifications.muted(context, from) || messages.with(from.id).none { it.new && it.id !in shown }) return
            closing = false
            fadeTo(1f)
        }
        for (pc in pcs()) if (MessageNotifications.muted(context, pc)) {
            for (message in messages.with(pc.id)) shown.add(message.id)
        } else if (speaker == null) messages.with(pc.id).firstOrNull { it.new && it.id !in shown }?.let {
            speaker = pc
            first = it.id
        }
        val pc = speaker ?: return
        val talk = messages.with(pc.id).dropWhile { it.id != first }
        name.text = pc.name
        val latest = talk.takeLast(4)
        val wanted = MessageNotifications.style(context, pc)
        if (latest != said || skin != wanted) {
            if (skin != wanted) applySkin(wanted)
            said = latest
            showLines()
        }
        if (visibility != VISIBLE) {
            alpha = 0f
            visibility = VISIBLE
            fadeTo(1f)
        }
        if (shown.addAll(talk.map { it.id }) && options == null) stay()
    }

    private fun applySkin(wanted: BubbleStyle) {
        skin = wanted
        background = skin.surface(dp)
        setPadding(pixels(12), pixels(9), pixels(12 + skin.tail), pixels(11))
        header.background = skin.titleBar(dp)
        header.setPadding(pixels(if (skin == BubbleStyle.WINDOWS_XP) 6 else 0), 0, 0, 0)
        val modern = skin == BubbleStyle.MODERN
        send.visibility = if (modern) VISIBLE else GONE
        name.textSize = if (modern) 16f else 13f
        val icon = header.getChildAt(0)
        icon.layoutParams = icon.layoutParams.apply {
            width = pixels(if (modern) 32 else 13)
            height = pixels(if (modern) 32 else 18)
        }
        icon.background = if (modern) GradientDrawable().apply { shape = GradientDrawable.OVAL; setColor(opaque(0x39314e)) } else null
        pixels(if (modern) 6 else 0).let { icon.setPadding(it, it, it, it) }
        name.setTextColor(skin.headerInk)
        gear.setColorFilter(skin.actionInk)
        dismiss.setTextColor(skin.actionInk)
        reply.setTextColor(skin.ink)
        reply.setHintTextColor(skin.muted)
        reply.background = GradientDrawable().apply {
            setColor(skin.input)
            setStroke(pixels(1), skin.inputEdge)
            if (skin == BubbleStyle.MODERN) cornerRadius = pixels(22).toFloat()
        }
        pixels(7).let { reply.setPadding(if (modern) pixels(14) else it, it, it, it) }
    }

    private fun fitWidth(media: Boolean) {
        resize?.let(::removeCallbacks)
        val text = said.filter { it.file == null }.maxOfOrNull { reply.paint.measureText(it.text).toInt() } ?: 0
        val target = maxOf(pixels(if (media) 320 else 248), text + pixels(32))
            .coerceAtMost(minOf(pixels(360), resources.displayMetrics.widthPixels - pixels(64)))
        val initial = width
        val start = SystemClock.uptimeMillis()
        val frames = object : Runnable {
            override fun run() {
                val t = if (initial == 0) 1f else ((SystemClock.uptimeMillis() - start) / 220f).coerceIn(0f, 1f)
                layoutParams = layoutParams.apply { width = (initial + (target - initial) * t * (2 - t)).toInt() }
                if (t < 1) postOnAnimation(this) else resize = null
            }
        }
        resize = frames
        postOnAnimation(frames)
    }

    private fun showLines() {
        lines.removeAllViews()
        val preview = said.lastOrNull {
            val type = it.text.substringAfterLast('.', "").lowercase()
            !it.mine && it.file?.startsWith("content://") == true && (type in photos || type in videos)
        }
        fitWidth(preview != null)
        if (preview != null) {
            val view = ImageView(context).apply {
                contentDescription = preview.text
                scaleType = ImageView.ScaleType.FIT_CENTER
                visibility = GONE
            }
            lines.addView(view, LayoutParams(LayoutParams.MATCH_PARENT, pixels(86)))
            java.util.concurrent.ForkJoinPool.commonPool().execute {
                val image = runCatching { context.contentResolver.loadThumbnail(android.net.Uri.parse(preview.file), android.util.Size(540, 280), null) }.getOrNull()
                if (image != null) post {
                    if (view.parent === lines) { view.setImageBitmap(image); view.visibility = VISIBLE }
                }
            }
        }
        var start = 0
        while (start < said.size) {
            val item = said[start]
            var end = start + 1
            while (end < said.size) {
                val next = said[end]
                if ((item.file == null) != (next.file == null) || (item.file != null && item.mine != next.mine)) break
                end++
            }
            val group = said.subList(start, end)
            if (item.file == null) lines.addView(words(14f).apply {
                maxLines = 2 * group.size + 1
                ellipsize = TextUtils.TruncateAt.END
                text = group.joinToString("\n") { if (it.mine) "You: ${it.text}" else it.text }
            }) else lines.addView(fileRows(group), LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT).apply { topMargin = pixels(3) })
            start = end
        }
    }

    private fun fileRows(group: List<Message>) = LinearLayout(context).apply {
        orientation = VERTICAL
        background = GradientDrawable().apply { setColor(skin.files); cornerRadius = pixels(if (skin == BubbleStyle.MODERN) 12 else 4).toFloat() }
        setPadding(pixels(6), pixels(3), pixels(6), pixels(4))
        if (group.first().mine) addView(words(11f).apply {
            text = "Files from you"
            setTextColor(skin.muted)
        })
        for (file in group) addView(LinearLayout(context).apply {
            gravity = Gravity.CENTER_VERTICAL
            addView(words(13f).apply {
                text = file.text
                isSingleLine = true
                ellipsize = TextUtils.TruncateAt.MIDDLE
            }, LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f))
            if (!file.mine) addView(ImageView(context).apply {
                setImageResource(R.drawable.message_folder)
                setColorFilter(skin.muted)
                contentDescription = "Open Downloads"
                pixels(7).let { setPadding(it, it, it, it) }
                setOnClickListener { open(context, "") }
            }, LayoutParams(pixels(34), pixels(34)))
        })
    }

    private fun notifications() {
        val pc = speaker ?: return
        if (closing || options != null) return
        removeCallbacks(leave)
        options = MessageNotifications.choose(context, pc) {
            options = null
            if (isAttachedToWindow && !closing) {
                if (MessageNotifications.muted(context, pc)) close() else {
                    look()
                    stay()
                }
            }
        }
    }

    private fun answer() {
        val pc = speaker ?: return
        if (closing || reply.text.isBlank()) return
        // Save the reply and read receipts together, before the new line scrolls older ones out of the bubble.
        if (!messages.sendText(context, pc, reply.text.toString(), said.mapTo(mutableSetOf()) { it.id })) return
        free()
        removeCallbacks(leave)
        postDelayed(leave, 2500)
    }

    private fun close() {
        if (closing || visibility == GONE) return
        closing = true
        free()
        removeCallbacks(leave)
        fadeTo(0f) {
            visibility = GONE
            speaker = null
            closing = false
            look()
        }
    }

    // Frame time keeps the bubble independent of the system animator scale.
    private fun fadeTo(target: Float, finished: () -> Unit = {}) {
        fade?.let(::removeCallbacks)
        val start = alpha
        val began = SystemClock.uptimeMillis()
        val frames = object : Runnable {
            override fun run() {
                val progress = ((SystemClock.uptimeMillis() - began) / 180f).coerceIn(0f, 1f)
                alpha = start + (target - start) * progress * (2f - progress)
                if (progress < 1f) postOnAnimation(this) else {
                    fade = null
                    finished()
                }
            }
        }
        fade = frames
        postOnAnimation(frames)
    }

    override fun onDetachedFromWindow() {
        options?.dismiss()
        resize?.let(::removeCallbacks)
        resize = null
        fade?.let(::removeCallbacks)
        fade = null
        removeCallbacks(leave)
        super.onDetachedFromWindow()
    }

    private fun free() {
        reply.text.clear()
        context.getSystemService(InputMethodManager::class.java).hideSoftInputFromWindow(windowToken, 0)
        reply.clearFocus()
        done()
    }

    private fun stay() {
        removeCallbacks(leave)
        postDelayed(leave, 15_000)
    }

    private fun pixels(value: Int) = (value * dp).toInt()

    private fun words(size: Float) = TextView(context).apply { textSize = size; setTextColor(skin.ink) }
}

/** The live notification and the settings preview share the same chrome. */
private class BubbleShape(private val skin: BubbleStyle, private val dp: Float) : Drawable() {
    private val path = Path()
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { strokeWidth = dp }
    override fun onBoundsChange(all: android.graphics.Rect) {
        val right = all.right - skin.tail * dp - dp
        path.reset()
        val radius = if (skin == BubbleStyle.MODERN) 18 * dp else 8 * dp
        path.addRoundRect(dp, dp, right, all.bottom - dp, radius, radius, Path.Direction.CW)
        if (skin.tail > 0) path.op(Path().apply {
            moveTo(right - 2 * dp, 14 * dp)
            lineTo(all.right - dp, 29 * dp)
            lineTo(right - 2 * dp, 29 * dp)
            close()
        }, Path.Op.UNION)
    }
    override fun draw(canvas: Canvas) {
        canvas.drawPath(path, paint.apply { style = Paint.Style.FILL; color = skin.fill })
        canvas.drawPath(path, paint.apply { style = Paint.Style.STROKE; color = skin.edge })
    }
    override fun setAlpha(alpha: Int) { }
    override fun setColorFilter(filter: ColorFilter?) { }
    @Deprecated("Android still asks for it") override fun getOpacity() = PixelFormat.TRANSLUCENT
}
