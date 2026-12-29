package chubby.phone

import androidx.compose.ui.geometry.Offset
import kotlin.math.abs

/**
 * What two and three fingers do besides Moonlight's own scrolling, right click and keyboard: spread two to look closer, and slide three like on a touchpad of Windows. Everything
 * is in pixels of the screen, [step] is how far a finger has to go until it counts.
 */
class Gestures(private val step: Float, private val zoom: (factor: Float, at: Offset, moved: Offset) -> Unit, private val slide: (Slide) -> Unit) {
    enum class Slide { LEFT, RIGHT, UP, DOWN }

    private var start = emptyList<Offset>()
    private var last = emptyList<Offset>()
    private var zooming = false

    /** Whether this touch belongs to a gesture of ours, until all fingers are gone. */
    var taken = false
        private set

    /** Where all fingers are now. None ends the touch. */
    fun feed(fingers: List<Offset>) {
        if (fingers.isEmpty()) {
            taken = false
            zooming = false
        }
        if (fingers.size != last.size) start = fingers
        else if (fingers.size == 2) {
            val grown = fingers.spread() - start.spread()
            // Two fingers that move together scroll.
            if (!taken && abs(grown) > step && abs(grown) > (fingers.middle() - start.middle()).getDistance()) {
                taken = true
                zooming = true
            }
            if (zooming) zoom(fingers.spread() / maxOf(1f, last.spread()), fingers.middle(), fingers.middle() - last.middle())
        } else if (fingers.size == 3 && !taken) {
            val (x, y) = fingers.middle() - start.middle()
            if (maxOf(abs(x), abs(y)) > 2 * step) {
                taken = true
                slide(if (abs(x) > abs(y)) if (x > 0) Slide.RIGHT else Slide.LEFT else if (y > 0) Slide.DOWN else Slide.UP)
            }
        }
        last = fingers
    }

    private fun List<Offset>.spread() = (this[0] - this[1]).getDistance()
    private fun List<Offset>.middle() = reduce(Offset::plus) / size.toFloat()
}
