package chubby.phone

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Typeface
import android.os.SystemClock
import android.text.TextPaint
import android.text.TextUtils
import android.view.View

/** Who is using the mouse or keyboard on the streamed picture. */
class ActivityLabels(context: Context, private val picture: View) : View(context) {
    private val dp = resources.displayMetrics.density
    private val text = TextPaint(Paint.ANTI_ALIAS_FLAG).apply {
        textSize = 12 * dp
        typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
        color = 0xfff4ebff.toInt()
    }
    private val surface = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0xff3e3153.toInt() }
    private val pictureAt = IntArray(2)
    private val overlayAt = IntArray(2)
    private val layoutChanged = View.OnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> invalidate() }
    private var mouse = ""
    private var mouseX = 0
    private var mouseY = 0
    private var typing = ""
    private var typingEnded = 0L

    init {
        isFocusable = false
        isClickable = false
        importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_NO
    }

    fun show(mouseBy: String, x: Int, y: Int, typingBy: String) {
        mouse = if (mouseBy.isEmpty()) "" else "Mouse · $mouseBy"
        mouseX = x.coerceIn(0, 65535)
        mouseY = y.coerceIn(0, 65535)
        if (typingBy.isNotEmpty()) {
            typing = "$typingBy is typing"
            typingEnded = 0L
        } else if (typing.isNotEmpty() && typingEnded == 0L) typingEnded = SystemClock.uptimeMillis()
        invalidate()
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        picture.addOnLayoutChangeListener(layoutChanged)
    }

    override fun onDetachedFromWindow() {
        picture.removeOnLayoutChangeListener(layoutChanged)
        super.onDetachedFromWindow()
    }

    override fun onDraw(canvas: Canvas) {
        if ((mouse.isEmpty() && typing.isEmpty()) || !picture.isShown) return
        picture.getLocationInWindow(pictureAt)
        getLocationInWindow(overlayAt)
        val left = (pictureAt[0] - overlayAt[0]).toFloat()
        val top = (pictureAt[1] - overlayAt[1]).toFloat()
        val videoWidth = picture.width * picture.scaleX
        val videoHeight = picture.height * picture.scaleY
        val start = maxOf(0f, left)
        val end = minOf(width.toFloat(), left + videoWidth)
        val above = maxOf(0f, top)
        val below = minOf(height.toFloat(), top + videoHeight)
        val margin = 5 * dp
        val lineHeight = 22 * dp
        val maxWidth = minOf(end - start - 2 * margin, 170 * dp)
        if (maxWidth <= 16 * dp || below - above < lineHeight + 2 * margin) return

        if (mouse.isNotEmpty()) {
            val x = left + mouseX / 65535f * videoWidth
            val y = top + mouseY / 65535f * videoHeight
            if (x in start..end && y in above..below) {
                val name = TextUtils.ellipsize(mouse, text, maxWidth - 12 * dp, TextUtils.TruncateAt.END).toString()
                val size = text.measureText(name) + 12 * dp
                val side = if (x + 10 * dp + size <= end - margin) x + 10 * dp else x - 8 * dp - size
                pill(canvas, name, side.coerceIn(start + margin, end - margin - size),
                    (y + 3 * dp).coerceIn(above + margin, below - lineHeight - margin), size, lineHeight, 1f)
            }
        }
        if (typing.isNotEmpty()) {
            val fade = if (typingEnded == 0L) 1f else (1f - (SystemClock.uptimeMillis() - typingEnded) / 250f).coerceAtLeast(0f)
            if (fade == 0f) {
                typing = ""
                typingEnded = 0L
                return
            }
            val name = TextUtils.ellipsize(typing, text, maxWidth - 12 * dp, TextUtils.TruncateAt.END).toString()
            val size = text.measureText(name) + 12 * dp
            pill(canvas, name, end - margin - size, below - lineHeight - margin, size, lineHeight, fade)
            if (typingEnded != 0L) postInvalidateOnAnimation()
        }
    }

    private fun pill(canvas: Canvas, label: String, x: Float, y: Float, width: Float, height: Float, opacity: Float) {
        surface.alpha = (235 * opacity).toInt()
        text.alpha = (255 * opacity).toInt()
        canvas.drawRoundRect(x, y, x + width, y + height, height / 2, height / 2, surface)
        canvas.drawText(label, x + 6 * dp, y + (height - text.ascent() - text.descent()) / 2, text)
    }
}
