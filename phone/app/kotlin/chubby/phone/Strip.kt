package chubby.phone

import android.app.Activity
import android.graphics.drawable.GradientDrawable
import android.view.View
import android.widget.ImageView
import android.widget.LinearLayout
import com.limelight.R

/** The flamingo at the edge of a stream. It opens a few buttons and closes them again by itself, so nothing covers the picture for long. */
class Strip(page: Activity, direct: Boolean, touch: (direct: Boolean) -> Unit, speak: () -> Unit, keyboard: () -> Unit, paste: () -> Unit, leave: () -> Unit) : LinearLayout(page) {
    private val dp = resources.displayMetrics.density
    private val buttons = LinearLayout(page).apply {
        orientation = VERTICAL
        visibility = GONE
        background = GradientDrawable().apply { setColor(0xf01b1c25.toInt()); cornerRadius = 20 * dp; setStroke(dp.toInt(), 0xff45465a.toInt()) }
    }
    private val close = Runnable { open(false) }
    private var direct = direct
    private val microphone = button(R.drawable.touch_microphone, "Microphone", speak)

    /** Whether the PC may hear this phone. */
    var speaks = false
        set(on) {
            field = on
            microphone.isSelected = on
            microphone.setColorFilter(if (on) 0xffff9db5.toInt() else 0xffe9e8f6.toInt())
            microphone.setBackgroundColor(if (on) 0xff3b2029.toInt() else 0)
        }

    init {
        orientation = VERTICAL
        gravity = android.view.Gravity.CENTER_HORIZONTAL
        val bird = button(R.drawable.flamingo, "ChubbyLight") { open(buttons.visibility == GONE) }
        addView(bird, LayoutParams((50 * dp).toInt(), (58 * dp).toInt()))
        addView(buttons)
        lateinit var how: ImageView
        fun show() {
            how.setImageResource(if (this.direct) R.drawable.touch_finger else R.drawable.touch_trackpad)
            how.contentDescription = if (this.direct) "Finger" else "Trackpad"
        }
        how = button(R.drawable.touch_trackpad, "") { this.direct = !this.direct; touch(this.direct); show() }
        show()
        for (one in listOf(how, microphone, button(R.drawable.touch_keyboard, "Keyboard") { open(false); keyboard() }, button(R.drawable.touch_paste, "Paste", paste),
                           button(R.drawable.touch_leave, "Leave", leave)))
            buttons.addView(one, LayoutParams((50 * dp).toInt(), (50 * dp).toInt()))
        open(false)
    }

    private fun button(picture: Int, name: String, press: () -> Unit) = ImageView(context).apply {
        setImageResource(picture)
        contentDescription = name
        scaleType = ImageView.ScaleType.FIT_CENTER
        (12 * dp).toInt().let { setPadding(it, it, it, it) }
        setOnClickListener { press(); stay() }
    }

    private fun open(open: Boolean) {
        buttons.visibility = if (open) View.VISIBLE else View.GONE
        animate().alpha(if (open) 1f else 0.45f).duration = 160
        stay()
    }

    private fun stay() {
        removeCallbacks(close)
        if (buttons.visibility == VISIBLE) postDelayed(close, 4000)
    }
}
