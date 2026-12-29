@file:Suppress("DEPRECATION")  // The camera library uses Android's older camera interface.

package chubby.phone

import android.Manifest
import android.content.pm.PackageManager
import android.graphics.Rect
import android.hardware.Camera
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.BlendMode
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.CompositingStrategy
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import com.google.zxing.LuminanceSource
import com.google.zxing.qrcode.QRCodeReader
import com.journeyapps.barcodescanner.BarcodeView
import com.journeyapps.barcodescanner.CameraPreview
import com.journeyapps.barcodescanner.Decoder
import com.journeyapps.barcodescanner.DecoderFactory
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.delay

/** The camera with a frame. It takes the first QR code it sees. A tap sets focus and brightness for that spot. */
@Composable
fun Scanner(cancel: () -> Unit, found: (String) -> Unit) {
    BackHandler(onBack = cancel)
    val context = LocalContext.current
    var allowed by remember { mutableStateOf(context.checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) }
    var asked by remember { mutableStateOf(false) }
    val permission = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { allowed = it; asked = true }
    LaunchedEffect(Unit) { if (!allowed) permission.launch(Manifest.permission.CAMERA) }
    if (!allowed) return Page {
        if (!asked) return@Page
        Words("ChubbyLight needs the camera for this", size = 26, weight = 700)
        Words("It only reads the code on your PC. You can allow the camera in the settings of your phone, under Apps.", color = Soft)
        Action("Back", onClick = cancel)
    }
    val camera = remember {
        BarcodeView(context).apply {
            decoderFactory = DecoderFactory { ScreenDecoder() }
            cameraSettings.isContinuousFocusEnabled = true
            addStateListener(object : CameraPreview.StateListener {
                // The code is what counts, not the dark room around the screen.
                override fun previewStarted() = lookAt(0.5f, 0.5f, 300)
                override fun previewSized() {}
                override fun previewStopped() {}
                override fun cameraError(error: Exception?) {}
                override fun cameraClosed() {}
            })
            decodeSingle { found(it.text) }
        }
    }
    val life = LocalLifecycleOwner.current
    LaunchedEffect(life) { life.repeatOnLifecycle(Lifecycle.State.RESUMED) { try { camera.resume(); awaitCancellation() } finally { camera.pause() } } }
    DisposableEffect(camera) { onDispose { camera.pause() } }
    var tapped by remember { mutableStateOf<Offset?>(null) }
    LaunchedEffect(tapped) { delay(900); tapped = null }
    Box(Modifier.fillMaxSize()) {
        AndroidView({ camera }, Modifier.fillMaxSize())
        Canvas(Modifier.fillMaxSize().graphicsLayer { compositingStrategy = CompositingStrategy.Offscreen }.pointerInput(camera) {
            detectTapGestures { tapped = it; camera.lookAt(it.x / size.width, it.y / size.height, 100) }
        }) {
            val side = minOf(size.width * 0.68f, size.height * 0.5f)
            val at = Offset((size.width - side) / 2, (size.height - side) * 0.45f)
            drawRect(Color(0xa0000000))
            drawRoundRect(Color.Black, at, Size(side, side), CornerRadius(26.dp.toPx()), blendMode = BlendMode.Clear)
            drawRoundRect(Lilac, at, Size(side, side), CornerRadius(26.dp.toPx()), Stroke(3.dp.toPx()))
            tapped?.let { drawCircle(Bright, 34.dp.toPx(), it, style = Stroke(2.dp.toPx())) }
        }
        Column(Modifier.fillMaxSize().safeDrawingPadding().padding(24.dp), Arrangement.SpaceBetween) {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Words("Point it at the code on your PC", size = 24, weight = 700)
                Words("Too bright or blurry? Tap the code.", color = Soft)
            }
            Action("Cancel", onClick = cancel)
        }
    }
}

/** Focus and brightness for one spot of the picture. The camera counts from -1000 to 1000, and as the phone lies in it, not as it is held. */
private fun BarcodeView.lookAt(x: Float, y: Float, reach: Int) = changeCameraParameters { camera ->
    val (across, down) = when (cameraInstance?.cameraRotation) {
        90 -> y to 1 - x
        180 -> 1 - x to 1 - y
        270 -> 1 - y to x
        else -> x to y
    }
    val left = (across * 2000 - 1000 - reach).toInt().coerceIn(-1000, 1000 - 2 * reach)
    val top = (down * 2000 - 1000 - reach).toInt().coerceIn(-1000, 1000 - 2 * reach)
    val spot = listOf(Camera.Area(Rect(left, top, left + 2 * reach, top + 2 * reach), 1000))
    if (camera.maxNumFocusAreas > 0) camera.focusAreas = spot
    if (camera.maxNumMeteringAreas > 0) camera.meteringAreas = spot
    camera
}

/** Reads a code from a screen. Every picture gets a second chance. */
private class ScreenDecoder : Decoder(QRCodeReader()) {
    override fun decode(source: LuminanceSource) = super.decode(source) ?: super.decode(Undazzled(source))
}

/** A bright screen dazzles the camera, and in the picture the light squares of the code eat into the dark ones. This gives the dark ones two pixels back on every side. */
class Undazzled(source: LuminanceSource) : LuminanceSource(source.width, source.height) {
    private val pixels = darkest(darkest(source.matrix, 1), width)

    private fun darkest(from: ByteArray, step: Int) = ByteArray(width * height) { at ->
        val place = if (step == 1) at % width else at / width
        val last = if (step == 1) width - 1 else height - 1
        (maxOf(-2, -place)..minOf(2, last - place)).minOf { from[at + it * step].toInt() and 0xff }.toByte()
    }

    override fun getMatrix() = pixels
    override fun getRow(y: Int, row: ByteArray?) = (row?.takeIf { it.size >= width } ?: ByteArray(width)).also { pixels.copyInto(it, 0, y * width, (y + 1) * width) }
}
