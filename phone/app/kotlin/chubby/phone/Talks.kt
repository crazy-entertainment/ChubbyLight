package chubby.phone

import android.app.DownloadManager
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.res.Configuration
import android.graphics.BitmapFactory
import android.net.Uri
import android.provider.OpenableColumns
import android.text.format.Formatter
import android.widget.Toast
import android.widget.VideoView
import android.widget.MediaController
import androidx.compose.ui.viewinterop.AndroidView
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.movableContentOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.produceState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.LinkAnnotation
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextLinkStyles
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import chubby.hive.Computer
import chubby.hive.Message
import chubby.hive.Message.Trouble
import com.limelight.R
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.net.URL
import java.text.DateFormat
import javax.net.ssl.HttpsURLConnection
import java.util.Date

private val webLink = Regex("""\bhttps?://[a-z0-9.-]+(?::\d+)?(?:[/?#][^\s<>"\\]*)?(?=\s|$)""", RegexOption.IGNORE_CASE)
private val documentType = Regex("[a-z0-9]{1,4}")
private val archives = setOf("zip", "rar", "7z", "gz", "tar", "bz2", "xz", "zst")
internal val photos = setOf("jpg", "jpeg", "png", "webp")
internal val videos = setOf("mp4", "mov", "webm", "mkv", "avi", "m4v")
private val audio = setOf("mp3", "wav", "m4a", "aac", "flac", "ogg", "opus")

@Composable
private fun thumbnail(file: String): ImageBitmap? {
    if (!file.startsWith("content://")) return null
    val resolver = LocalContext.current.contentResolver
    val image by produceState<ImageBitmap?>(null, file) {
        value = withContext(Dispatchers.IO) {
            try { resolver.loadThumbnail(Uri.parse(file), android.util.Size(640, 640), null).asImageBitmap() }
            catch (_: Exception) { null } // May have been moved or deleted.
        }
    }
    return image
}

/** The two places of the app. The way between them is below, or on the left when the phone is held sideways. */
@Composable
fun Places(house: House) {
    var messages by rememberSaveable { mutableStateOf(false) }
    var talk by rememberSaveable { mutableStateOf<String?>(null) }
    var settings by rememberSaveable { mutableStateOf(false) }
    if (settings) return Settings(house) { settings = false }
    if (house.conflict) return Box(Modifier.safeDrawingPadding()) { Computers(house) { settings = true } }
    house.computers.find { it.id == talk }?.let { pc -> return Talk(house, pc) { talk = null } }
    BackHandler(messages) { messages = false }
    val place: @Composable (Modifier, String, Int, Boolean) -> Unit = { modifier, name, icon, here ->
        val color = if (messages == here) Lilac else Color(0xff9a9bad)
        Column(modifier.clip(RoundedCornerShape(16.dp)).selectable(messages == here, role = Role.Tab) { messages = here }.padding(vertical = 8.dp), Arrangement.spacedBy(2.dp), Alignment.CenterHorizontally) {
            Box {
                Image(painterResource(icon), null, Modifier.padding(horizontal = 14.dp).size(24.dp), colorFilter = ColorFilter.tint(color))
                if (here) Count(house.computers.sumOf { house.unread(it) }, Modifier.align(Alignment.TopEnd))
            }
            Words(name, size = 12, weight = 600, color = color)
        }
    }
    val ways: @Composable (Modifier) -> Unit = {
        place(it, "Computers", R.drawable.place_computers, false)
        place(it, "Messages", R.drawable.place_messages, true)
    }
    // It stays as it is when the phone is turned.
    val page = remember(house) { movableContentOf { if (messages) Talks(house) { talk = it } else Computers(house) { settings = true } } }
    if (LocalConfiguration.current.orientation == Configuration.ORIENTATION_LANDSCAPE) Row(Modifier.fillMaxSize().safeDrawingPadding()) {
        Column(Modifier.fillMaxHeight().width(100.dp).padding(8.dp), Arrangement.spacedBy(6.dp, Alignment.CenterVertically)) { ways(Modifier.fillMaxWidth()) }
        Box(Modifier.weight(1f)) { page() }
    } else Column(Modifier.fillMaxSize().safeDrawingPadding()) {
        Box(Modifier.weight(1f)) { page() }
        Row(Modifier.fillMaxWidth().padding(14.dp, 4.dp)) { ways(Modifier.weight(1f)) }
    }
}

@Composable
private fun Count(news: Int, modifier: Modifier = Modifier) {
    if (news > 0) Box(modifier.height(19.dp).widthIn(min = 19.dp).background(Lilac, CircleShape).padding(horizontal = 5.dp), Alignment.Center) { Words("$news", size = 12, weight = 700, color = Color(0xff211937)) }
}

/** Whoever wrote something new comes first, then whoever was in touch last. */
@Composable
private fun Talks(house: House, open: (String) -> Unit) = LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(18.dp, 22.dp)) {
    item { Words("Messages", Modifier.padding(bottom = 12.dp), size = 30, weight = 700) }
    items(house.computers.sortedWith(compareBy({ pc -> house.unread(pc) == 0 }, { pc -> -(house.with(pc).lastOrNull()?.time ?: 0) })), { it.id }) { pc ->
        val last = house.with(pc).lastOrNull()
        val news = house.unread(pc)
        Row(Modifier.fillMaxWidth().clickable { open(pc.id) }.padding(vertical = 12.dp), Arrangement.spacedBy(14.dp), Alignment.CenterVertically) {
            Landscape(house, pc, Modifier.size(58.dp, 44.dp).clip(RoundedCornerShape(11.dp)))
            Column(Modifier.weight(1f)) {
                Words(pc.name, weight = if (news > 0) 700 else 600, lines = 1)
                if (last != null) Words((if (last.mine) "You: " else "") + last.text.replace('\n', ' '), size = 14, weight = if (news > 0) 700 else 400, color = if (news > 0) Bright else Soft, lines = 1)
            }
            Count(news)
        }
        Box(Modifier.fillMaxWidth().height(1.dp).background(Color(0xff22232c)))
    }
}

/** With whatever the user has for it. A folder has no address, so Android shows all downloads. */
internal fun open(context: Context, file: String) {
    val see = if (file.isEmpty()) Intent(DownloadManager.ACTION_VIEW_DOWNLOADS) else Intent(Intent.ACTION_VIEW, Uri.parse(file)).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
    try { context.startActivity(see) } catch (error: Exception) { Toast.makeText(context, "No app here opens this.", Toast.LENGTH_LONG).show() }
}

/** Android's own window for photos and files. Only those that really are files. */
private object Files : ActivityResultContracts.OpenMultipleDocuments() {
    override fun createIntent(context: Context, input: Array<String>) = super.createIntent(context, input).addCategory(Intent.CATEGORY_OPENABLE)
}

private val youtube = Regex("""^https?://(?:youtu\.be/|(?:(?:www|m|music)\.)?youtube\.com/(?:watch\?(?:[^&#]*&)*v=|(?:shorts|live|embed)/))([a-z0-9_-]{11})(?:[?&#/]|$)""", RegexOption.IGNORE_CASE)
internal fun videoId(link: String) = youtube.find(link)?.groupValues?.get(1)

// Only send the ID to YouTube. Ignore URLs and HTML from the metadata.
private fun previewBytes(url: String, limit: Int): ByteArray {
    val connection = URL(url).openConnection() as HttpsURLConnection
    return try {
        connection.instanceFollowRedirects = false
        connection.connectTimeout = 5000
        connection.readTimeout = 5000
        require(connection.responseCode == 200 && connection.contentLength <= limit)
        connection.inputStream.use { input ->
            val bytes = ByteArray(limit + 1)
            var size = 0
            while (size <= limit) {
                val count = input.read(bytes, size, bytes.size - size)
                if (count < 0) break
                size += count
            }
            require(size <= limit)
            bytes.copyOf(size)
        }
    } finally { connection.disconnect() }
}

private fun preview(id: String): Card? = runCatching {
    val info = JSONObject(String(previewBytes("https://www.youtube.com/oembed?format=json&url=https%3A%2F%2Fwww.youtube.com%2Fwatch%3Fv%3D$id", 32768), Charsets.UTF_8))
    val title = info.getString("title").take(300)
    require(title.isNotBlank())
    val image = runCatching {
        val data = previewBytes("https://i.ytimg.com/vi/$id/hqdefault.jpg", 512 * 1024)
        BitmapFactory.decodeByteArray(data, 0, data.size)?.asImageBitmap()
    }.getOrNull()
    Card(title, image, info.optString("author_name").take(100))
}.getOrNull()

private val previewIO = Dispatchers.IO.limitedParallelism(2)

private fun openLink(context: Context, uri: Uri) {
    try { context.startActivity(Intent(Intent.ACTION_VIEW, uri)) }
    catch (_: Exception) { Toast.makeText(context, "Cannot open this link.", Toast.LENGTH_SHORT).show() }
}

@Composable
private fun Link(link: String, multiple: Boolean, standalone: Boolean) {
    val context = LocalContext.current
    val id = videoId(link)
    val eligible = id != null || Web.eligible(link)
    var requested by remember(link) { mutableStateOf(id != null || (eligible && settingsOf(context).getBoolean(Web.key, false))) }
    val card by produceState<Card?>(null, link, requested) {
        if (requested) value = withContext(previewIO) { if (id == null) Web.load(link) else preview(id) }
    }
    LinkContent(link, card, standalone)
    if (eligible && !requested) {
        val label = if (multiple) "Preview ${Uri.parse(link).host}" else "Preview"
        Words(label, Modifier.clickable(role = Role.Button) { requested = true }.padding(vertical = 5.dp),
            size = 13, color = Lilac, weight = 600, lines = 1)
    }
}

@Composable
internal fun LinkContent(link: String, card: Card?, standalone: Boolean) {
    val context = LocalContext.current
    val uri = Uri.parse(link).normalizeScheme()
    val width = if (standalone && card != null) Modifier.width(360.dp) else Modifier
    if (standalone) {
        Words(link, width.combinedClickable(onClick = { openLink(context, uri) }, onLongClickLabel = "Copy link", onLongClick = {
            context.getSystemService(ClipboardManager::class.java).setPrimaryClip(ClipData.newPlainText("Link", link))
        }), size = 15, color = Color(0xff85d2ff), lines = if (card == null) Int.MAX_VALUE else 1)
    }
    if (card == null) return
    val id = videoId(link)
    val shape = RoundedCornerShape(9.dp)
    Column(width.widthIn(max = 360.dp).clip(shape).background(if (id == null) Lilac else Color(0xffff454f)).padding(start = 4.dp)
        .background(Panel).clickable { openLink(context, uri) }.padding(10.dp), Arrangement.spacedBy(6.dp)) {
        Words(if (id == null) uri.host.orEmpty() else "YouTube", size = 12, color = Soft, lines = 1)
        if (card.author.isNotBlank()) Words(card.author, size = 13, weight = 600, lines = 1)
        if (card.title.isNotBlank()) Words(card.title, color = Color(0xff73c6ff), size = 15, weight = 600, lines = 3)
        if (card.description.isNotBlank()) Words(card.description, size = 13, color = Soft, lines = 3)
        card.image?.let { image ->
            Box(Modifier.fillMaxWidth().aspectRatio(16f / 9f), contentAlignment = Alignment.Center) {
                Image(image, null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop)
                if (id != null) Words("▶", Modifier.background(Color(0xc8111219), shape).padding(14.dp, 6.dp))
            }
        }
    }
}

@Composable
private fun Receipt(message: Message) {
    val delivered = !message.waits
    val read = delivered && message.read
    val color = if (read) Color(0xff5ecaff) else Soft
    Canvas(Modifier.size(20.dp, 16.dp).semantics { contentDescription = if (read) "Read" else if (delivered) "Delivered" else "Sent" }) {
        fun line(x: Int, y: Int, endX: Int, endY: Int) {
            drawLine(color, Offset(x.dp.toPx(), y.dp.toPx()), Offset(endX.dp.toPx(), endY.dp.toPx()), 1.7.dp.toPx(), StrokeCap.Round)
        }
        line(1, 8, 5, 12)
        line(5, 12, 12, 4)
        if (delivered) {
            line(9, 10, 11, 12)
            line(11, 12, 18, 4)
        }
    }
}

@Composable
internal fun DownloadsButton() {
    val context = LocalContext.current
    Image(painterResource(R.drawable.message_folder), "Open Downloads",
        Modifier.size(48.dp).clip(CircleShape).clickable(role = Role.Button) { open(context, "") }.padding(14.dp),
        colorFilter = ColorFilter.tint(Bright))
}

@Composable
private fun DocumentIcon(type: String) {
    Box(Modifier.size(38.dp), contentAlignment = Alignment.Center) {
        Image(painterResource(R.drawable.message_document), null, Modifier.size(38.dp))
        Box(Modifier.padding(top = 14.dp).clip(RoundedCornerShape(4.dp))
            .background(when (type) { "pdf" -> Color(0xffd93e51); in archives -> Color(0xff986318); else -> Color(0xff6653b0) }).padding(horizontal = 5.dp, vertical = 1.dp)) {
            Words(type.uppercase(), size = 11, weight = 700, color = Color.White)
        }
    }
}

@Composable
private fun InlinePlayer(file: String, stop: () -> Unit) {
    val context = LocalContext.current
    Box(Modifier.fillMaxWidth().height(184.dp).background(Color(0xff12131b)), contentAlignment = Alignment.Center) {
        AndroidView(factory = { owner ->
            VideoView(owner).apply {
                val controls = MediaController(owner)
                setMediaController(controls)
                setOnErrorListener { _, _, _ ->
                    Toast.makeText(context, "Playback unavailable.", Toast.LENGTH_SHORT).show()
                    stop()
                    true
                }
                setOnPreparedListener { start(); controls.show() }
                setOnCompletionListener { stop() }
                setVideoURI(Uri.parse(file))
            }
        }, modifier = Modifier.fillMaxSize(), onRelease = { it.stopPlayback() })
        Box(Modifier.align(Alignment.TopEnd).padding(6.dp).size(36.dp).clip(CircleShape)
            .background(Color(0x99000000)).clickable(role = Role.Button, onClickLabel = "Close player", onClick = stop),
            contentAlignment = Alignment.Center) { Words("×", size = 20) }
    }
}

@Composable
private fun Bubble(message: Message, playing: Boolean, play: (Boolean) -> Unit) {
    val context = LocalContext.current
    val file = message.file
    val shape = RoundedCornerShape(17.dp)
    val surface = if (message.mine) Color(0xff483c6a) else Color(0xff2b2b36)
    if (file != null) {
        val folder = file.isEmpty()
        val type = if (folder) "" else message.text.substringAfterLast('.', "").lowercase()
        val image = if (type in photos || type in videos) thumbnail(file) else null
        val ratio = image?.let { it.width.toFloat() / it.height }
        val media = file.startsWith("content://") && (type in videos || type in audio)
        val document = image == null && !media
        val width = if (media || ratio == null) 324.dp else (320 * ratio).coerceIn(150f, 272f).dp
        Column(Modifier.width(width).clip(shape).background(surface)) {
            val click = if (file.isEmpty()) Modifier else Modifier.clickable { open(context, file) }
            if (media && type in audio) VoiceNote(file, playing, play)
            else if (media && playing) InlinePlayer(file) { play(false) }
            else if (media) {
                Box(Modifier.fillMaxWidth().height(184.dp)
                    .background(Color(0xff171821)).clickable(role = Role.Button, onClickLabel = "Play") { play(true) },
                    contentAlignment = Alignment.Center) {
                    if (image != null) Image(image, null, Modifier.fillMaxSize())
                    Box(Modifier.size(44.dp).clip(CircleShape).background(Color(0xaa151522)),
                        contentAlignment = Alignment.Center) { Words("▶", size = 18) }
                }
            } else if (image != null && ratio != null) {
                Image(image, message.text, Modifier.align(Alignment.CenterHorizontally)
                    .width(width.coerceAtMost((320 * ratio).dp)).aspectRatio(ratio).then(click))
            }
            Row(Modifier.fillMaxWidth().heightIn(min = if (document) 64.dp else 48.dp)
                .padding(start = 12.dp, end = 4.dp), verticalAlignment = Alignment.CenterVertically) {
                if (folder) Image(painterResource(R.drawable.message_folder), null, Modifier.size(38.dp), colorFilter = ColorFilter.tint(Color(0xffffcf63)))
                else if (document) DocumentIcon(type.takeIf { it.matches(documentType) } ?: "file")
                Column(Modifier.weight(1f).then(if (image == null && !media) click else Modifier)
                    .padding(start = if (document) 10.dp else 0.dp, top = 12.dp, bottom = 12.dp)) {
                    BasicText(message.text, style = TextStyle(color = Bright, fontSize = 14.sp),
                        maxLines = 1, overflow = TextOverflow.MiddleEllipsis)
                    if (folder) Words("Folder", size = 12, color = Soft)
                    else if (document && file.startsWith("content://")) {
                        val size by produceState<Long?>(null, file) {
                            value = withContext(Dispatchers.IO) {
                                runCatching {
                                    context.contentResolver.query(Uri.parse(file), arrayOf(OpenableColumns.SIZE), null, null, null)?.use {
                                        if (it.moveToFirst() && !it.isNull(0)) it.getLong(0) else null
                                    }
                                }.getOrNull()
                            }
                        }
                        size?.takeIf { it >= 0 }?.let { Words(Formatter.formatShortFileSize(context, it), size = 12, color = Soft) }
                    }
                }
                if (!message.mine) DownloadsButton()
            }
        }
        return
    }
    Column(Modifier.clip(shape).background(surface)
        .padding(14.dp, 10.dp), Arrangement.spacedBy(6.dp)) {
        val links = remember(message.text) { webLink.findAll(message.text).toList() }
        if (links.isEmpty()) Words(message.text)
        else {
            val standalone = links.singleOrNull()?.value == message.text.trim()
            if (!standalone) BasicText(buildAnnotatedString {
                append(message.text)
                for (link in links) addLink(LinkAnnotation.Url(link.value, TextLinkStyles(SpanStyle(color = Color(0xff85d2ff)))) {
                    openLink(context, Uri.parse(link.value).normalizeScheme())
                }, link.range.first, link.range.last + 1)
            }, style = TextStyle(Bright, 15.sp))
            for (link in links.distinctBy { it.value }.take(3)) androidx.compose.runtime.key(link.value) {
                Link(link.value, links.size > 1, standalone)
            }
        }
    }
}

@Composable
private fun Talk(house: House, pc: Computer, back: () -> Unit) = Column(Modifier.fillMaxSize().safeDrawingPadding().padding(horizontal = 18.dp)) {
    val messages = house.with(pc)
    var playing by remember(pc.id) { mutableStateOf<String?>(null) }
    val dates = remember { DateFormat.getDateInstance(DateFormat.MEDIUM) }
    val clock = remember { java.text.SimpleDateFormat("HH:mm", java.util.Locale.ROOT) }
    val rows = remember(messages) { albums(messages) }
    LaunchedEffect(pc.id, messages) { house.read(pc, messages.filter { it.new }.map { it.id }) }
    val context = LocalContext.current
    var notifications by remember(pc.id) { mutableStateOf(MessageNotifications.label(context, pc)) }
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.weight(1f)) { Top(pc.name, back) }
        Row(Modifier.heightIn(min = 48.dp).clip(CircleShape).clickable(role = Role.Button, onClickLabel = "Message notifications") {
            MessageNotifications.choose(context, pc) { notifications = MessageNotifications.label(context, pc) }
        }.padding(horizontal = 10.dp), horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
            Words(notifications, size = 12, color = Soft, lines = 1)
            Image(painterResource(R.drawable.place_settings), null, Modifier.size(21.dp), colorFilter = ColorFilter.tint(Soft))
        }
    }
    // The newest is always in sight, also above the keyboard.
    LazyColumn(Modifier.weight(1f).fillMaxWidth(), reverseLayout = true, verticalArrangement = Arrangement.spacedBy(8.dp)) {
        itemsIndexed(rows.asReversed(), { _, row -> row.first().id }) { index, row ->
            val pos = rows.lastIndex - index
            val message = row.last()
            val day = dates.format(Date(message.time))
            val next = rows.getOrNull(pos + 1)?.first()
            val grouped = next != null && next.mine == message.mine && kotlin.math.abs(next.time - message.time) < 300000 &&
                day == dates.format(Date(next.time))
            Column(Modifier.fillMaxWidth(), horizontalAlignment = if (message.mine) Alignment.End else Alignment.Start) {
                if (pos == 0 || day != dates.format(Date(rows[pos - 1].last().time)))
                    Words(day, Modifier.align(Alignment.CenterHorizontally).padding(vertical = 8.dp), size = 12, weight = 600, color = Soft)
                Box(Modifier.padding(start = if (message.mine) 54.dp else 0.dp, end = if (message.mine) 0.dp else 54.dp)) {
                    if (row.size > 1) PhotoAlbum(row)
                    else Bubble(message, playing == message.id) { playing = if (it) message.id else null }
                }
                val state = when {
                    !message.mine -> null
                    message.trouble == Trouble.GONE -> "The file is no longer there"
                    message.trouble == Trouble.FAILED -> "Couldn’t be sent"
                    message.trouble == Trouble.REFUSED -> "Blocked by ${pc.name}"
                    else -> null
                }
                if (!grouped || message.trouble != null) Row(Modifier.padding(horizontal = 14.dp).padding(top = 4.dp), Arrangement.spacedBy(5.dp), Alignment.CenterVertically) {
                    Words(listOfNotNull(clock.format(Date(message.time)), state).joinToString(" · "),
                        size = 12, color = if (message.trouble == null) Soft else Color(0xffffd78e))
                    if (message.mine && state == null) Receipt(message)
                }
            }
        }
    }
    var text by rememberSaveable(pc.id) { mutableStateOf("") }
    val (note, record) = androidx.compose.runtime.key(pc.id) { rememberRecording { playing = null } }
    val mic = !note.active && text.isBlank()
    Row(Modifier.padding(vertical = 12.dp), Arrangement.spacedBy(9.dp), Alignment.Bottom) {
        val shape = RoundedCornerShape(15.dp)
        val pick = rememberLauncherForActivityResult(Files) { house.write(pc, it) }
        Box(Modifier.size(50.dp).clip(shape).background(Panel).border(1.dp, Edge, shape).clickable(role = Role.Button) {
            if (note.active) note.cancel() else pick.launch(arrayOf("*/*"))
        }, Alignment.Center) {
            if (note.active) Words("×", Modifier.semantics { contentDescription = "Cancel recording" }, size = 26)
            else Image(painterResource(R.drawable.touch_attach), "Send a photo or file", Modifier.size(22.dp))
        }
        if (note.active) LiveMeter(note, Modifier.weight(1f))
        else BasicTextField(text, { text = it.take(1300) }, Modifier.weight(1f).background(Panel, shape).border(1.dp, Edge, shape).heightIn(min = 50.dp).padding(15.dp, 14.dp),
            textStyle = TextStyle(Bright, 16.sp), cursorBrush = SolidColor(Lilac), maxLines = 5, decorationBox = { field -> if (text.isEmpty()) Words("Message", color = Soft); field() })
        Box(Modifier.size(50.dp).clip(shape).background(Lilac).clickable(
            enabled = !note.active || note.ms >= 500, role = Role.Button) {
            when {
                note.active -> note.finish()?.let { house.write(pc, listOf(it)) }
                mic -> record()
                else -> if (house.write(pc, text)) text = ""
            }
        }, Alignment.Center) {
            if (mic) Image(painterResource(R.drawable.touch_microphone), "Record voice note",
                Modifier.size(24.dp), colorFilter = ColorFilter.tint(Color(0xff211937)))
            else Image(painterResource(R.drawable.touch_send), if (note.active) "Send voice note" else "Send", Modifier.size(24.dp), colorFilter = ColorFilter.tint(Color(0xff211937)))
        }
    }
}
