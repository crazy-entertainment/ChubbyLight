package chubby.phone

import android.content.Context
import android.media.AudioFormat
import android.media.MediaCodec
import android.media.MediaExtractor
import android.media.MediaFormat
import android.media.MediaPlayer
import android.net.Uri
import android.os.SystemClock
import android.widget.Toast
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.*
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import java.nio.ByteOrder
import kotlin.coroutines.coroutineContext
import kotlinx.coroutines.isActive
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.sqrt

private val decoding = Semaphore(1)
internal data class Wave(val duration: Int, val peaks: IntArray = intArrayOf())

// Decode once off the UI thread, with no audio output. Long tracks still have an ordinary seek bar.
internal suspend fun waveform(context: Context, uri: Uri): Wave = withContext(Dispatchers.IO) {
    decoding.withPermit {
        val source = MediaExtractor()
        var duration = 0
        try {
            source.setDataSource(context, uri, null)
            val track = (0 until source.trackCount).first { source.getTrackFormat(it).getString(MediaFormat.KEY_MIME)?.startsWith("audio/") == true }
            source.selectTrack(track)
            val format = source.getTrackFormat(track)
            val length = format.getLong(MediaFormat.KEY_DURATION)
            duration = (length / 1000).coerceIn(0, Int.MAX_VALUE.toLong()).toInt()
            if (duration !in 1..900000) return@withPermit Wave(duration)
            val decoder = MediaCodec.createDecoderByType(format.getString(MediaFormat.KEY_MIME)!!)
            try {
                decoder.configure(format, null, null, 0)
                decoder.start()
                val info = MediaCodec.BufferInfo()
                val bars = IntArray(96)
                var ended = false
                var rate = format.getInteger(MediaFormat.KEY_SAMPLE_RATE)
                var channels = format.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
                val until = SystemClock.elapsedRealtime() + 7000
                while (coroutineContext.isActive && SystemClock.elapsedRealtime() < until) {
                    if (!ended) {
                        val index = decoder.dequeueInputBuffer(5000)
                        if (index >= 0) {
                            val size = source.readSampleData(decoder.getInputBuffer(index)!!, 0)
                            ended = size < 0
                            if (ended) decoder.queueInputBuffer(index, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM)
                            else {
                                decoder.queueInputBuffer(index, 0, size, source.sampleTime, 0)
                                source.advance()
                            }
                        }
                    }
                    val index = decoder.dequeueOutputBuffer(info, 5000)
                    if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                        val pcm = decoder.outputFormat
                        rate = pcm.getInteger(MediaFormat.KEY_SAMPLE_RATE)
                        channels = pcm.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
                        if (pcm.containsKey(MediaFormat.KEY_PCM_ENCODING) && pcm.getInteger(MediaFormat.KEY_PCM_ENCODING) != AudioFormat.ENCODING_PCM_16BIT) break
                    }
                    if (index < 0) continue
                    val data = decoder.getOutputBuffer(index)?.order(ByteOrder.nativeOrder())?.asShortBuffer()
                    if (data != null && info.presentationTimeUs in 0..length) {
                        for (i in 0 until data.remaining()) {
                            val time = info.presentationTimeUs + (i / channels) * 1000000L / rate
                            val bar = (time * bars.size / length).toInt()
                            if (bar !in bars.indices) break
                            bars[bar] = max(bars[bar], abs(data[i].toInt()))
                        }
                    }
                    decoder.releaseOutputBuffer(index, false)
                    if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) return@withPermit Wave(duration, bars)
                }
            } finally { decoder.release() }
        } catch (_: Exception) {
            // An unavailable decoder or removed file must not stop the chat.
        } finally { source.release() }
        Wave(duration)
    }
}

internal fun voiceTime(ms: Int): String {
    val seconds = ms / 1000
    return "${seconds / 60}:${(seconds % 60).toString().padStart(2, '0')}"
}

@Composable
internal fun VoiceNote(file: String, active: Boolean, select: (Boolean) -> Unit) = key(file) {
    val context = LocalContext.current
    val uri = remember { Uri.parse(file) }
    val wave by produceState(Wave(0)) { value = waveform(context, uri) }
    var position by remember { mutableIntStateOf(0) }
    var actual by remember { mutableIntStateOf(0) }
    val length = actual.takeIf { it > 0 } ?: wave.duration
    var player by remember { mutableStateOf<MediaPlayer?>(null) }
    var speed by remember { mutableFloatStateOf(1f) }
    fun failed() {
        select(false)
        Toast.makeText(context, "Playback unavailable.", Toast.LENGTH_SHORT).show()
    }
    fun setSpeed(current: MediaPlayer, rate: Float) {
        try {
            current.playbackParams = current.playbackParams.setSpeed(rate)
            speed = rate
        } catch (_: IllegalArgumentException) {
            Toast.makeText(context, "This speed is unavailable.", Toast.LENGTH_SHORT).show()
        } catch (_: IllegalStateException) { failed() }
    }
    if (active) {
        DisposableEffect(Unit) {
            val current = MediaPlayer()
            current.setOnErrorListener { _, _, _ -> failed(); true }
            current.setOnCompletionListener { position = 0; select(false) }
            current.setOnPreparedListener {
                actual = it.duration
                player = it
                if (position > 0) it.seekTo(position.toLong(), MediaPlayer.SEEK_CLOSEST)
                it.start()
                if (speed != 1f) setSpeed(it, speed)
            }
            try { current.setDataSource(context, uri); current.prepareAsync() } catch (_: Exception) { failed() }
            onDispose { player = null; current.release() }
        }
        LaunchedEffect(player) {
            val current = player ?: return@LaunchedEffect
            while (isActive) { delay(125); if (current.isPlaying) position = current.currentPosition }
        }
    }
    fun seek(fraction: Float) {
        position = (fraction.coerceIn(0f, 1f) * length).toInt()
        player?.seekTo(position.toLong(), MediaPlayer.SEEK_CLOSEST)
    }
    Row(Modifier.fillMaxWidth().padding(start = 10.dp, end = 14.dp, top = 8.dp),
        horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
        val ink = Color(0xff211b34)
        Box(Modifier.size(48.dp).clip(CircleShape).background(Lilac)
            .semantics { contentDescription = if (active) "Pause voice note" else "Play voice note" }
            .clickable(role = Role.Button) { select(!active) }, contentAlignment = Alignment.Center) {
            Canvas(Modifier.size(20.dp)) {
                if (active) for (x in listOf(.2f, .6f)) drawRect(ink, Offset(size.width*x, size.height*.15f), Size(size.width*.2f, size.height*.7f))
                else drawPath(Path().apply { moveTo(size.width*.25f, size.height*.12f); lineTo(size.width*.85f, center.y); lineTo(size.width*.25f, size.height*.88f); close() }, ink)
            }
        }
        val fraction = if (length > 0) (position.toFloat() / length).coerceIn(0f, 1f) else 0f
        Canvas(Modifier.weight(1f).height(48.dp).semantics {
            contentDescription = "Playback position"
            progressBarRangeInfo = ProgressBarRangeInfo(fraction, 0f..1f)
            if (length > 0) setProgress { seek(it); true }
        }.pointerInput(length) { detectTapGestures { seek(it.x / size.width) } }
            .pointerInput(length) { detectHorizontalDragGestures { change, _ -> seek(change.position.x / size.width) } }) {
            val pad = 4.dp.toPx()
            val width = (size.width - 2*pad).coerceAtLeast(1f)
            val count = (width / 4.7.dp.toPx()).toInt().coerceIn(1, 96)
            val bars = wave.peaks
            val highest = max(1, bars.maxOrNull() ?: 1)
            val at = pad + fraction * width
            if (bars.isEmpty()) {
                drawLine(Soft, Offset(pad,center.y), Offset(pad+width,center.y), 3.dp.toPx())
                drawLine(Lilac, Offset(pad,center.y), Offset(at,center.y), 3.dp.toPx())
            } else for (i in 0 until count) {
                var peak = 0
                for (j in i * bars.size / count until (i+1) * bars.size / count) peak = max(peak, bars[j])
                val amplitude = 15.dp.toPx() * sqrt(peak.toFloat() / highest)
                val x = pad + (i+.5f)*width/count
                drawLine(if (x <= at) Lilac else Color(0xff918fa8), Offset(x, center.y-amplitude), Offset(x, center.y+amplitude), 3.dp.toPx(), StrokeCap.Round)
            }
            if (length > 0) drawCircle(Bright, pad, Offset(at,center.y))
        }
        val time = if (position == 0 && !active) length else position
        Words(if (length > 0) voiceTime(time) else "–:––", size = 13)
        Box(Modifier.widthIn(min = 48.dp).heightIn(min = 48.dp).clip(CircleShape).clickable(role = Role.Button, onClickLabel = "Playback speed") {
            val next = when (speed) { 1f -> 1.5f; 1.5f -> 2f; else -> 1f }
            val current = player
            if (current == null) speed = next else setSpeed(current, next)
        }, Alignment.Center) {
            Words(when (speed) { 1f -> "1×"; 1.5f -> "1.5×"; else -> "2×" },
                Modifier.background(Night, CircleShape).padding(6.dp, 4.dp), size = 12, weight = 600, lines = 1)
        }
    }
}
