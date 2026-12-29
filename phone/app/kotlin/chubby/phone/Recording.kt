package chubby.phone

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.media.MediaRecorder
import android.net.Uri
import android.os.SystemClock
import android.widget.Toast
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import androidx.core.content.FileProvider
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import kotlinx.coroutines.delay
import java.io.File
import java.util.UUID
import kotlin.math.sqrt

internal class Recording(private val context: Context) {
    private var draft: File? = null
    private var recorder by mutableStateOf<MediaRecorder?>(null)
    val active get() = recorder != null
    var ms by mutableIntStateOf(0)
        private set
    val peaks = mutableStateListOf<Int>()

    fun error() {
        cancel()
        Toast.makeText(context, "Could not record. Check microphone access and available storage.", Toast.LENGTH_LONG).show()
    }

    @Suppress("DEPRECATION")
    fun start() {
        if (active) return
        try {
            val file = File.createTempFile("voice-", ".m4a", context.cacheDir)
            draft = file
            ms = 0
            peaks.clear()
            val mic = if (android.os.Build.VERSION.SDK_INT >= 31) MediaRecorder(context) else MediaRecorder()
            recorder = mic
            mic.setAudioSource(MediaRecorder.AudioSource.MIC)
            mic.setOutputFormat(MediaRecorder.OutputFormat.MPEG_4)
            mic.setAudioEncoder(MediaRecorder.AudioEncoder.AAC)
            mic.setAudioSamplingRate(44100)
            mic.setAudioEncodingBitRate(96000)
            mic.setOutputFile(file)
            mic.setOnErrorListener { failed, _, _ -> if (failed === recorder) error() }
            mic.prepare()
            mic.start()
        } catch (_: Exception) { error() }
    }

    suspend fun measure() {
        val mic = recorder ?: return
        val start = SystemClock.elapsedRealtime()
        while (mic === recorder) {
            delay(50)
            if (mic !== recorder) break
            ms = (SystemClock.elapsedRealtime() - start).toInt()
            if (peaks.size == 256) peaks.removeAt(0)
            try { peaks.add(mic.maxAmplitude) } catch (_: IllegalStateException) { error() }
        }
    }

    fun cancel() {
        recorder?.release()
        recorder = null
        draft?.delete()
        draft = null
    }

    fun finish(): Uri? {
        val mic = recorder ?: return null
        val file = draft ?: return null
        return try {
            mic.stop()
            val dir = File(context.filesDir, "notes/${UUID.randomUUID()}")
            val note = File(dir, "Voice note.m4a")
            val uri = FileProvider.getUriForFile(context, "${context.packageName}.copies", note)
            check(file.length() > 0 && dir.mkdirs() && file.renameTo(note))
            uri
        } catch (_: Exception) { error(); null }
        finally { cancel() }
    }
}

@Composable
internal fun rememberRecording(onStart: () -> Unit): Pair<Recording, () -> Unit> {
    val context = LocalContext.current
    val owner = LocalLifecycleOwner.current
    val note = remember { Recording(context) }
    val begin = {
        if (owner.lifecycle.currentState.isAtLeast(Lifecycle.State.STARTED)) {
            onStart()
            note.start()
        }
    }
    val permission = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { allowed ->
        if (allowed) begin() else note.error()
    }
    DisposableEffect(owner) {
        val observer = LifecycleEventObserver { _, event -> if (event == Lifecycle.Event.ON_STOP) note.cancel() }
        owner.lifecycle.addObserver(observer)
        onDispose { owner.lifecycle.removeObserver(observer); note.cancel() }
    }
    LaunchedEffect(note.active) { if (note.active) note.measure() }
    BackHandler(note.active) { note.cancel() }
    return note to {
        if (context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) begin()
        else permission.launch(Manifest.permission.RECORD_AUDIO)
    }
}

@Composable
internal fun LiveMeter(note: Recording, modifier: Modifier) {
    Row(modifier.height(50.dp).clip(RoundedCornerShape(15.dp)).background(Panel).padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(9.dp)) {
        Canvas(Modifier.size(8.dp)) { drawCircle(Color(0xfffc818d)) }
        Words(voiceTime(note.ms), size = 14)
        Canvas(Modifier.weight(1f).height(36.dp)) {
            val step = 5.dp.toPx()
            val bars = (size.width / step).toInt()
            // Use the visible sample range. A floor keeps room noise quiet.
            val start = (note.peaks.size - bars).coerceAtLeast(0)
            val ceiling = (start until note.peaks.size).maxOfOrNull { note.peaks[it] }?.coerceAtLeast(4096) ?: 4096
            for (i in 0 until bars) {
                val peak = note.peaks.getOrNull(note.peaks.lastIndex - i)
                val h = if (peak == null || peak < 160) .2f else 15.dp.toPx() * sqrt(peak.toFloat() / ceiling)
                val x = size.width - (i + .5f) * step
                drawLine(if (peak == null) Color(0xff545267) else Lilac, Offset(x,center.y-h), Offset(x,center.y+h), 3.dp.toPx(), StrokeCap.Round)
            }
        }
    }
}
