package chubby.hive

import android.annotation.SuppressLint
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import java.io.IOException
import java.io.OutputStream
import java.net.Socket
import kotlin.concurrent.thread
import org.json.JSONObject

/**
 * This phone as a microphone of the PC it watches, see features/microphone/Microphone.cpp. The phone only records while a program over there listens, and Android shows that.
 * If the PC takes none, [unwanted] is told and nothing more happens.
 */
class Microphone(door: () -> Socket?, private val unwanted: (Microphone) -> Unit) : Conversation(door) {
    @Volatile private var listening = false

    init { begin() }

    override fun refused() {
        if (!over) unwanted(this)
        end()
    }

    override fun converse(line: Socket) {
        val orders = line.getInputStream().bufferedReader()
        val voice = line.getOutputStream()
        voice.write("{\"microphone\":true}\n".toByteArray())
        var speaker: Thread? = null
        try {
            while (true) {
                val now = JSONObject(orders.readLine() ?: return).getBoolean("listening")
                listening = false
                speaker?.join()
                listening = now
                speaker = if (now) thread { speak(voice) } else null
            }
        } finally {
            listening = false
            speaker?.join()
        }
    }

    @SuppressLint("MissingPermission")
    private fun speak(voice: OutputStream) {
        val head = "{\"voice\":$PIECE}\n".toByteArray()
        val packet = head + ByteArray(PIECE)
        while (listening) {
            var recorder: AudioRecord? = null
            try {
                // As for a call, so Android takes out what the PC says through the speaker of this phone.
                recorder = AudioRecord(MediaRecorder.AudioSource.VOICE_COMMUNICATION, RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT,
                    maxOf(AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT), 10 * PIECE))
                recorder.startRecording()
                while (listening && recorder.read(packet, head.size, PIECE) == PIECE) voice.write(packet)
            } catch (error: IOException) {
                return
            } catch (error: RuntimeException) { /* There is none, or something else has it, such as a call. */ } finally { recorder?.release() }
            if (listening) Thread.sleep(1000)
        }
    }

    private companion object {
        const val RATE = 48000
        const val PIECE = RATE / 100 * 2  // 10 ms with 16 bits, see features/microphone/Sound.h.
    }
}
