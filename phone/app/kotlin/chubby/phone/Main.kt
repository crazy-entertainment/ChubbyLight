package chubby.phone

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.viewModels
import androidx.compose.animation.Crossfade
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.Path
import androidx.compose.runtime.key
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.ColorMatrix
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import androidx.lifecycle.withResumed
import chubby.hive.Computer
import com.limelight.R

class Main : ComponentActivity() {
    private val house by viewModels<House>()

    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge(SystemBarStyle.dark(0), SystemBarStyle.dark(0))
        super.onCreate(savedInstanceState)
        setContent { Pages(house) }
    }
}

@Composable
private fun Pages(house: House) {
    var scanning by rememberSaveable { mutableStateOf(false) }
    Box(Modifier.fillMaxSize().background(Night)) {
        val way = house.way
        when {
            !house.ready -> {}
            way != null -> OnTheWay(way, house::answer)
            house.stream != null -> Page { Spinner() }
            scanning -> Scanner({ scanning = false }) { scanning = false; house.join(it) }
            house.joined && !house.removed -> Places(house)
            else -> Welcome(house.removed) { scanning = true }
        }
    }
    val life = LocalLifecycleOwner.current
    val context = LocalContext.current
    LaunchedEffect(house.stream) { house.stream?.let { page -> life.withResumed { context.startActivity(page); house.stream = null } } }
    if (house.joined) LaunchedEffect(life) { life.repeatOnLifecycle(Lifecycle.State.STARTED) { house.watch() } }
}

/** One thing at a time, in the middle and never wider than comfortable. */
@Composable
fun Page(content: @Composable () -> Unit) =
    Box(Modifier.fillMaxSize().safeDrawingPadding().padding(24.dp), Alignment.Center) { Column(Modifier.widthIn(max = 420.dp), Arrangement.spacedBy(14.dp)) { content() } }

@Composable
private fun Welcome(removed: Boolean, scan: () -> Unit) = Page {
    Image(painterResource(R.drawable.flamingo), null, Modifier.height(96.dp))
    Spacer(Modifier.height(4.dp))
    Words(if (removed) "This phone was removed" else "Your PCs, right here", size = 29, weight = 700)
    Words((if (removed) "It isn’t in your Hive any more. To bring it back, open " else "Open ") + "ChubbyLight on one of your PCs and choose “Add device”, then “Phone”. It shows a code.", color = Soft)
    Spacer(Modifier.height(8.dp))
    Action("Scan code", primary = true, onClick = scan)
}

@Composable
private fun OnTheWay(way: Way, answer: (String?) -> Unit) = Page {
    BackHandler { answer(null) }
    when (way.step) {
        "failed" -> {
            Words("That didn’t work", size = 26, weight = 700)
            Words(way.problem, color = Soft)
            Action("Back", onClick = { answer(null) })
        }
        "pin", "password" -> {
            val pin = way.step == "pin"
            var text by remember(way) { mutableStateOf("") }
            val focus = remember { FocusRequester() }
            val enough = if (pin) text.length == 8 else text.isNotEmpty()
            LaunchedEffect(way) { focus.requestFocus() }
            Words(if (pin) "One-time PIN" else if (way.pc == null) "Joining password" else "Password", size = 26, weight = 700)
            Words(if (pin) "Enter the 8-digit PIN ${way.pc ?: "your PC"} shows now." else "${way.pc ?: "Your Hive"} asks for a password.", color = Soft)
            BasicTextField(text, { text = if (pin) it.filter(Char::isDigit).take(8) else it.take(1024) },
                Modifier.fillMaxWidth().focusRequester(focus).background(Panel, RoundedCornerShape(15.dp)).border(1.dp, Lilac, RoundedCornerShape(15.dp)).padding(18.dp, 15.dp),
                textStyle = TextStyle(Bright, 19.sp), cursorBrush = SolidColor(Lilac), singleLine = true, visualTransformation = PasswordVisualTransformation(),
                keyboardOptions = KeyboardOptions(keyboardType = if (pin) KeyboardType.NumberPassword else KeyboardType.Password, imeAction = ImeAction.Done),
                keyboardActions = KeyboardActions { if (enough) answer(text) })
            if (way.wrong) Words(if (pin) "Incorrect PIN. Try again." else "Incorrect password. Try again.", color = Wrong)
            Action(if (way.pc == null) "Join" else "Open", primary = true, enabled = enough) { answer(text) }
            Action("Cancel") { answer(null) }
        }
        else -> {
            val asking = way.step == "ask"
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                Spinner()
                Words(if (asking) "Waiting for approval" else if (way.pc == null) "Joining your Hive" else "Connecting to ${way.pc}…", size = 22, weight = 700)
            }
            if (asking) Words("Someone at ${way.pc ?: "your PC"} has to say yes.", color = Soft)
            if (asking || way.pc != null) Action("Cancel") { answer(null) }
        }
    }
}

@Composable
fun Computers(house: House, settings: () -> Unit) {
    var choosing by rememberSaveable { mutableStateOf<String?>(null) }
    val shown = house.computers.filter { it.hosts }
    val pc = shown.find { it.id == choosing }
    if (pc != null) StreamPicker(house, pc) { choosing = null }
    else if (choosing != null) LaunchedEffect(choosing) { choosing = null }
    LazyVerticalGrid(GridCells.Adaptive(300.dp), Modifier.fillMaxSize(), contentPadding = PaddingValues(18.dp, 22.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp), horizontalArrangement = Arrangement.spacedBy(14.dp)) {
        item(span = { GridItemSpan(maxLineSpan) }) {
            Row(Modifier.padding(bottom = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f)) {
                    Words("Computers", size = 30, weight = 700)
                    Words(if (house.conflict) "Sharing paused" else if (house.checking) "Checking availability…" else "${shown.count { it.online }} of ${shown.size} online", size = 14, color = Soft)
                }
                Image(painterResource(R.drawable.place_settings), "Settings", Modifier.offset(x = 12.dp).clip(CircleShape).clickable(role = Role.Button, onClick = settings).padding(12.dp).size(24.dp))
            }
        }
        if (house.conflict) item(span = { GridItemSpan(maxLineSpan) }) {
            Words("Your PCs disagree about who has access. Open My Hive on a PC to review the changes.", color = Soft)
        }
        if (shown.isEmpty() && house.computers.isNotEmpty()) item(span = { GridItemSpan(maxLineSpan) }) {
            Words("None of your PCs shares its screen. Open Settings → Features on a PC and add “Host” to see it here.", color = Soft)
        }
        items(shown, { it.id }) { computer ->
            Tile(house, computer) { choosing = computer.id }
        }
    }
}

/** Every PC is a landscape, as in the window on the PC. */
@Composable
fun Landscape(house: House, pc: Computer, modifier: Modifier, variant: Int = 0) {
    val art = house.background(pc)
    val background by produceState<ImageBitmap?>(null, art) { value = art.await() }
    val picture = background ?: return Box(modifier.background(Panel))
    val zoom = 1f + (variant % 4) * .065f
    Image(picture, null, modifier.graphicsLayer { scaleX = if (variant % 2 == 1) -zoom else zoom; scaleY = zoom }, contentScale = ContentScale.Crop,
        colorFilter = if (pc.online) null else ColorFilter.colorMatrix(ColorMatrix().apply { setToSaturation(0.2f); timesAssign(ColorMatrix().apply { setToScale(0.5f, 0.5f, 0.5f, 1f) }) }))
    if (variant > 0) Box(modifier.background((if (variant % 2 == 1) Color(0xff8471be) else Color(0xff37667e)).copy(alpha = .06f + (variant % 3) * .04f)))
}

internal val Computer.needsVirtualDisplay get() = remote && monitors.isEmpty()
internal val Computer.quickMonitor get() = if (sharing) null else monitors.firstOrNull()?.id

@Composable
private fun Tile(house: House, pc: Computer, open: () -> Unit) {
    val shape = RoundedCornerShape(17.dp)
    val checking = house.checking && !pc.online
    val waking = !pc.online && pc.id in house.waking
    val state = when {
        checking -> "Checking…"
        waking -> "Wake sent"
        !pc.online -> "Offline"
        pc.changing -> "Updating screens…"
        pc.sharing -> "Sharing"
        else -> "Online"
    }
    Box(Modifier.fillMaxWidth().aspectRatio(16f / 9f).clip(shape).background(Panel)
        .clickable(role = Role.Button, onClickLabel = "Open ${pc.name}", onClick = open)) {
        Picture(house, pc, house.screens[pc.id])
        Box(Modifier.fillMaxSize().background(Brush.verticalGradient(0.38f to Color.Transparent, 1f to Color(0xf5070915))))
        Row(Modifier.align(Alignment.BottomStart).fillMaxWidth().padding(16.dp, 14.dp),
            Arrangement.spacedBy(10.dp), Alignment.CenterVertically) {
            Column(Modifier.weight(1f), Arrangement.spacedBy(2.dp)) {
                Words(pc.name, size = 19, weight = 650, lines = 1)
                Row(horizontalArrangement = Arrangement.spacedBy(7.dp), verticalAlignment = Alignment.CenterVertically) {
                    if (waking) Spinner(14.dp)
                    else Box(Modifier.size(7.dp).background(if (pc.online) Color(0xff79e2ba) else Soft, CircleShape))
                    Crossfade(state) { Words(it, size = 13, color = Color(0xffdedeea), lines = 1) }
                }
            }
            if (pc.online || pc.cards.isNotEmpty()) {
                val action = if (!pc.online) "Wake" else if (pc.sharing) "Join" else "Stream"
                key(pc.id, pc.online, pc.monitors, pc.remote, pc.sharing) {
                    Box(Modifier.widthIn(min = 48.dp).height(48.dp).clip(CircleShape)
                        .background(Color(0xfff3f0ff))
                        .clickable(!checking && !waking && !pc.changing, onClickLabel = "$action ${pc.name}", role = Role.Button) {
                            if (!pc.online) house.wake(pc)
                            else house.open(pc, pc.quickMonitor, virtual = pc.needsVirtualDisplay)
                        }, Alignment.Center) {
                        if (pc.online) Canvas(Modifier.size(16.dp)) {
                            val triangle = Path().apply {
                                moveTo(size.width * 0.22f, 0f)
                                lineTo(size.width, center.y)
                                lineTo(size.width * 0.22f, size.height)
                                close()
                            }
                            drawPath(triangle, Color(0xff171327))
                        } else Words(action, Modifier.padding(horizontal = 14.dp), size = 15, weight = 650, color = Color(0xff171327), lines = 1)
                    }
                }
            }
        }
    }
}

@Composable
private fun Picture(house: House, pc: Computer, image: ImageBitmap?, variant: Int = 0) {
    // A locked or newly blurred desktop must never fade through from an earlier frame.
    key(pc.shows, pc.blurred, pc.changing) {
        Crossfade(if (pc.online && pc.shows && !pc.changing) image else null, Modifier.fillMaxSize()) {
            if (it == null) Landscape(house, pc, Modifier.fillMaxSize(), variant)
            else Image(it, null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop)
        }
    }
}

@Composable
private fun StreamPicker(house: House, pc: Computer, dismiss: () -> Unit) {
    val context = LocalContext.current
    val screens = pc.monitors
    var chosen by rememberSaveable(pc.id) { mutableStateOf(screens.firstOrNull()?.id) }
    LaunchedEffect(screens) { if (chosen == null) chosen = screens.firstOrNull()?.id }
    val index = screens.indexOfFirst { it.id == chosen }
    var virtual by rememberSaveable(pc.id, pc.remote) { mutableStateOf(false) }
    val automatic = chosen == null && pc.needsVirtualDisplay
    val useVirtual = pc.remote && (automatic || virtual)
    val missing = !useVirtual && index < 0 && (chosen != null || screens.isNotEmpty())
    val waking = pc.id in house.waking && !pc.online
    val monitor = screens.getOrNull(index)
    var direction by remember { mutableStateOf(0) }
    var arrival by remember { mutableStateOf(0f) }
    LaunchedEffect(chosen) {
        if (direction == 0) return@LaunchedEffect
        val step = direction
        val start = withFrameNanos { it }
        do {
            val left = withFrameNanos { (1f - (it - start) / 240_000_000f).coerceAtLeast(0f) }
            arrival = step * left * left * left
        } while (left > 0f)
        direction = 0
    }
    val name = when {
        useVirtual -> "Virtual display"
        missing -> "Screen unavailable"
        monitor == null -> "Main monitor"
        monitor.name.isBlank() -> "Monitor ${index+1}"
        screens.count { it.name == monitor.name } > 1 -> "${monitor.name} · ${index+1}"
        else -> monitor.name
    }
    var pictures by remember(pc) { mutableStateOf(emptyMap<String, ImageBitmap>()) }
    LaunchedEffect(pc) {
        if (pc.online && pc.shows && !pc.changing && screens.isNotEmpty()) pictures = house.previews(pc)
    }
    var quality by rememberSaveable(pc.id) { mutableStateOf(false) }
    val defaults = remember { StreamDefaults(context) }
    val shape = RoundedCornerShape(20.dp)
    Dialog(onDismissRequest = { if (quality) quality = false else dismiss() }, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        Column(Modifier.safeDrawingPadding().padding(12.dp).widthIn(max = 440.dp).fillMaxWidth().clip(shape)
            .background(Panel).border(1.dp, Color(0xff4d4e57), shape).verticalScroll(rememberScrollState()).padding(18.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                Words(pc.name, Modifier.weight(1f), size = 23, weight = 700, lines = 1)
                Box(Modifier.size(48.dp).clip(CircleShape).background(Color(0xff292a35))
                    .clickable(role = Role.Button, onClick = dismiss).semantics { contentDescription = "Close" }, Alignment.Center) {
                    Words("×", size = 22)
                }
            }
            val frame = RoundedCornerShape(14.dp)
            Box(Modifier.fillMaxWidth().aspectRatio(16f / 9f)) {
                val picture = if (useVirtual) null else pictures[chosen] ?: house.screens[pc.id]?.takeIf { index == 0 }
                Box(Modifier.fillMaxSize().clip(frame).border(1.dp, Lilac, frame)) {
                    key(chosen, useVirtual) {
                        Box(Modifier.fillMaxSize().graphicsLayer {
                            translationX = arrival * size.width * .24f
                            alpha = 1f - kotlin.math.abs(arrival)
                        }) { Picture(house, pc, picture, if (useVirtual) 0 else index.coerceAtLeast(0)) }
                    }
                }
                if (pc.online && !pc.changing) {
                    Words(defaults.summary, Modifier.padding(10.dp).clip(RoundedCornerShape(9.dp)).background(Color(0xdb111221))
                        .clickable(role = Role.Button, onClickLabel = "Stream quality") { quality = !quality }
                        .padding(12.dp), size = 13, weight = 600)
                    if (!useVirtual && (screens.size > 1 || missing && screens.isNotEmpty())) {
                        for (next in listOf(false, true)) {
                            val label = if (next) "Next screen" else "Previous screen"
                            Box(Modifier.align(if (next) Alignment.CenterEnd else Alignment.CenterStart)
                                .offset(x = if (next) 18.dp else (-18).dp).size(48.dp).clip(CircleShape)
                                .background(Color(0xffc9baff)).border(3.dp, Panel, CircleShape).semantics { contentDescription = label }
                                .clickable(role = Role.Button) {
                                    val step = if (next) 1 else -1
                                    direction = step
                                    arrival = step.toFloat()
                                    chosen = screens[if (missing) 0 else (index + step + screens.size) % screens.size].id
                                }, Alignment.Center) {
                                Words(if (next) "›" else "‹", Modifier.offset(y = (-2).dp), size = 32, weight = 700, color = Color(0xff201637))
                            }
                        }
                    }
                }
            }
            if (pc.online) {
                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                    Words(if (pc.changing) "Updating screens…" else name, Modifier.weight(1f), size = 14, weight = 600, color = Lilac, lines = 1)
                    if (!useVirtual && screens.size > 1 && !missing) Words("${index+1} / ${screens.size}", size = 13, color = Soft)
                }
                if (quality) {
                    Words("Stream defaults on this phone", size = 14, color = Soft)
                    defaults.Controls(quickOnly = true)
                }
                if (pc.remote) CheckRow("Replace physical screens with a virtual display", useVirtual,
                    enabled = !automatic && !pc.changing) { virtual = it }
                key(pc.id, chosen, useVirtual, pc.sharing) {
                    Action(if (pc.changing) "Waiting for monitors…" else if (pc.sharing) "Join stream" else "Stream",
                        primary = true, enabled = !pc.changing && !missing) {
                        house.open(pc, if (useVirtual) null else chosen, useVirtual)
                        dismiss()
                    }
                }
            } else {
                Words(if (waking) "Wake sent. Waiting for ${pc.name} to come online…" else "${pc.name} is offline.", color = Soft)
                if (pc.cards.isNotEmpty()) Action(if (waking) "Wake sent" else "Wake", primary = true, enabled = !waking && !house.checking) { house.wake(pc) }
            }
        }
    }
}
