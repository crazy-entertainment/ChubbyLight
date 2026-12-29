package chubby.phone

import androidx.activity.compose.BackHandler
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.limelight.R

// The same looks as the window on the PC, see client/ui/Look.qml and Action.qml.
val Night = Color(0xff101116)
val Panel = Color(0xff1b1c25)
val Edge = Color(0xff30313d)
val Lilac = Color(0xffbbabff)
val Bright = Color(0xfff6f5fc)
val Soft = Color(0xffb9bbcc)
val Wrong = Color(0xffffaaa6)

@Composable
fun Words(text: String, modifier: Modifier = Modifier, size: Int = 16, weight: Int = 400, color: Color = Bright, align: TextAlign = TextAlign.Start, lines: Int = Int.MAX_VALUE) =
    BasicText(text, modifier, TextStyle(color, size.sp, FontWeight(weight), lineHeight = (size * 1.35f).sp, letterSpacing = if (size > 24) (-0.6).sp else 0.sp, textAlign = align),
        maxLines = lines, overflow = TextOverflow.Ellipsis)

@Composable
fun Action(text: String, modifier: Modifier = Modifier, primary: Boolean = false, enabled: Boolean = true, onClick: () -> Unit) {
    val shape = RoundedCornerShape(15.dp)
    Box(modifier.fillMaxWidth().heightIn(min = 50.dp).alpha(if (enabled) 1f else 0.55f).clip(shape).background(if (primary) Lilac else Panel)
        .border(1.dp, if (primary) Color.Transparent else Edge, shape).clickable(enabled, role = Role.Button, onClick = onClick).padding(16.dp, 12.dp), Alignment.Center) {
        Words(text, weight = 600, color = if (primary) Color(0xff1b1236) else Bright, align = TextAlign.Center)
    }
}

/** What a page is about, and the way back. */
@Composable
fun Top(title: String, back: () -> Unit) {
    BackHandler(onBack = back)
    Row(Modifier.padding(vertical = 12.dp), verticalAlignment = Alignment.CenterVertically) {
        Image(painterResource(R.drawable.touch_back), "Back", Modifier.offset(x = (-12).dp).clip(CircleShape).clickable(role = Role.Button, onClick = back).padding(12.dp).size(24.dp))
        Words(title, size = 23, weight = 700, lines = 1)
    }
}

/** A few that exclude each other, side by side: what they are called and what they mean. */
@Composable
fun OneOf(options: Map<String, String>, now: String, choose: (String) -> Unit) {
    val shape = RoundedCornerShape(15.dp)
    val measure = rememberTextMeasurer()
    BoxWithConstraints(Modifier.fillMaxWidth().background(Panel, shape).border(1.dp, Edge, shape).padding(4.dp)) {
        val style = TextStyle(fontSize = 15.sp, fontWeight = FontWeight.SemiBold)
        val widest = options.keys.maxOf { measure.measure(it, style).size.width } + with(LocalDensity.current) { 12.dp.roundToPx() }
        // Keep equally sized choices, including at larger system font sizes.
        val columns = when {
            widest * options.size <= constraints.maxWidth -> options.size
            options.size == 4 -> 2
            else -> 1
        }
        Column(Modifier.selectableGroup()) {
            for (line in options.entries.chunked(columns)) Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                for ((name, value) in line) {
                    val selected = value == now
                    Box(Modifier.weight(1f).heightIn(min = 48.dp).clip(RoundedCornerShape(11.dp))
                        .background(if (selected) Lilac else Color.Transparent)
                        .selectable(selected, role = Role.RadioButton) { if (!selected) choose(value) }.padding(horizontal = 4.dp), Alignment.Center) {
                        Words(name, size = 15, weight = 600, color = if (selected) Night else Bright, align = TextAlign.Center)
                    }
                }
            }
        }
    }
}

@Composable
fun CheckRow(title: String, checked: Boolean, enabled: Boolean = true, hint: String? = null, change: (Boolean) -> Unit) {
    val shape = RoundedCornerShape(5.dp)
    Row(Modifier.fillMaxWidth().heightIn(min = 48.dp).alpha(if (enabled) 1f else .55f)
        .toggleable(checked, enabled, Role.Checkbox, onValueChange = change).padding(vertical = 8.dp),
        Arrangement.spacedBy(12.dp), Alignment.CenterVertically) {
        Column(Modifier.weight(1f), Arrangement.spacedBy(4.dp)) {
            Words(title, size = 15, weight = 550)
            if (hint != null) Words(hint, size = 13, color = Soft)
        }
        Box(Modifier.size(20.dp).background(if (checked) Lilac else Color.Transparent, shape)
            .border(1.dp, Lilac, shape), Alignment.Center) {
            if (checked) Canvas(Modifier.size(12.dp)) {
                val joint = center.copy(x = size.width * .38f, y = size.height * .78f)
                drawLine(Night, center.copy(x = 0f), joint, 2.dp.toPx(), StrokeCap.Round)
                drawLine(Night, joint, center.copy(x = size.width, y = size.height * .16f), 2.dp.toPx(), StrokeCap.Round)
            }
        }
    }
}

/** Turns for as long as it is there. */
@Composable
fun Spinner(size: Dp = 22.dp) {
    val turn by rememberInfiniteTransition().animateFloat(0f, 360f, infiniteRepeatable(tween(950, easing = LinearEasing)))
    Canvas(Modifier.size(size)) {
        rotate(turn) { drawArc(Brush.sweepGradient(listOf(Color.Transparent, Color(0xffd6c2ff))), 10f, 330f, false, style = Stroke(3.dp.toPx(), cap = StrokeCap.Round)) }
    }
}
