package chubby.phone

import android.graphics.ImageDecoder
import android.net.Uri
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import chubby.hive.Message
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

internal object PhotoLayout {
    init { System.loadLibrary("chubby") }
    external fun tiles(sizes: FloatArray): FloatArray
}

private fun Message.photo() = batch != null && !waits && trouble == null && file?.startsWith("content://") == true &&
    text.substringAfterLast('.', "").lowercase() in photos

internal fun albums(messages: List<Message>): List<List<Message>> {
    val rows = mutableListOf<List<Message>>()
    var i = 0
    while (i < messages.size) {
        val first = messages[i]
        var end = i + 1
        if (first.photo()) while (end < messages.size && end - i < 5) {
            val next = messages[end]
            if (!next.photo() || next.mine != first.mine || next.batch != first.batch) break
            end++
        }
        rows.add(messages.subList(i, end))
        i = end
    }
    return rows
}

@Composable
private fun photoImage(file: String, limit: Int): ImageBitmap? {
    val resolver = LocalContext.current.contentResolver
    val image by produceState<ImageBitmap?>(null, file) {
        value = withContext(Dispatchers.IO) {
            try {
                ImageDecoder.decodeBitmap(ImageDecoder.createSource(resolver, Uri.parse(file))) { decoder, info, _ ->
                    val longest = maxOf(info.size.width, info.size.height)
                    decoder.setTargetSampleSize((longest - 1) / limit + 1)
                }.asImageBitmap()
            } catch (_: Exception) { null }
        }
    }
    return image
}

@Composable
private fun PhotoViewer(files: List<Message>, start: Int, close: () -> Unit) {
    Dialog(onDismissRequest = close, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        val pager = rememberPagerState(initialPage = start.coerceAtMost(files.lastIndex)) { files.size }
        Column(Modifier.fillMaxSize().background(Night).safeDrawingPadding()) {
            Top(files[pager.currentPage.coerceAtMost(files.lastIndex)].text, close)
            HorizontalPager(state = pager, modifier = Modifier.weight(1f)) { i ->
                val photo = files[i]
                val image = photoImage(photo.file!!, 2048)
                Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                    if (image != null) Image(image, photo.text, Modifier.fillMaxSize(), contentScale = ContentScale.Fit)
                    else Words(photo.text, color = Soft, lines = 1)
                }
            }
            Words("${pager.currentPage + 1} of ${files.size}", Modifier.align(Alignment.CenterHorizontally).padding(16.dp), color = Soft)
        }
    }
}

@Composable
internal fun PhotoAlbum(files: List<Message>) {
    val images = files.map { photoImage(it.file!!, 640) }
    val cells = remember(images) {
        PhotoLayout.tiles(FloatArray(files.size) { i -> images[i]?.let { it.width.toFloat() / it.height } ?: 1f })
    }
    val last = cells.size - 4
    var viewing by remember { mutableIntStateOf(-1) }
    if (viewing >= 0) PhotoViewer(files, viewing) { viewing = -1 }
    Column(Modifier.width(388.dp).clip(RoundedCornerShape(15.dp))) {
        BoxWithConstraints(Modifier.fillMaxWidth().aspectRatio(1f / (cells[last + 1] + cells[last + 3]))) {
            val unit = maxWidth
            files.forEachIndexed { i, message ->
                val j = i * 4
                val x = unit * cells[j]
                val y = unit * cells[j + 1]
                val gapX = if (x > 0.dp) 3.dp else 0.dp
                val gapY = if (y > 0.dp) 3.dp else 0.dp
                Box(Modifier.offset(x + gapX, y + gapY).size(unit * cells[j + 2] - gapX, unit * cells[j + 3] - gapY)
                    .background(Panel).clickable(role = Role.Button, onClickLabel = "View photo") { viewing = i },
                    contentAlignment = Alignment.Center) {
                    val image = images[i]
                    if (image == null) Words(message.text, size = 12, color = Soft, lines = 1)
                    else Image(image, message.text, Modifier.fillMaxSize(), contentScale = ContentScale.Crop)
                }
            }
        }
        Row(Modifier.fillMaxWidth().height(44.dp).background(Color(if (files.first().mine) 0xff483c6a else 0xff2b2b36))
            .padding(start = 14.dp, end = 4.dp), verticalAlignment = Alignment.CenterVertically) {
            Words("${files.size} photos", Modifier.weight(1f), size = 13, weight = 500)
            if (!files.first().mine) DownloadsButton()
        }
    }
}
