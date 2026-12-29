package chubby.hive

import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.IOException
import java.net.Socket
import kotlin.concurrent.thread
import org.json.JSONObject

/**
 * What a feature of this phone has to say to the same one on the PC it watches. A broken connection is no reason to stop, so it begins anew until [end]. [door] leads to the
 * feature there, or to nothing if the PC doesn't want that.
 */
abstract class Conversation(private val door: () -> Socket?) {
    private var line: Socket? = null
    @Volatile protected var over = false
        private set
    protected val talk = Thread {
        while (!over) {
            try {
                val open = door()
                if (open == null) refused() else open.use {
                    synchronized(this) { line = it }
                    if (!over) converse(it)
                }
            } catch (error: Throwable) { /* The connection broke, or the PC said nonsense, perhaps more than fits in here. */ }
            Thread.sleep(1000)
        }
    }

    protected fun begin() = talk.start()
    protected abstract fun converse(line: Socket)
    // File or message sharing may have been switched off only for a moment.
    protected open fun refused() = Thread.sleep(15_000)

    /** The last chance to say something. */
    protected open fun leave() { }

    fun end() {
        over = true
        // Android wants nothing about a network on the thread of the pages.
        thread {
            leave()
            synchronized(this) { line?.close() }
        }
    }
}

/** What a feature on a PC says is lines of JSON, see features/shared/Talk.h. */
internal fun DataInputStream.words(): JSONObject {
    val line = ByteArrayOutputStream()
    while (true) {
        val next = readByte().toInt()
        if (next == '\n'.code) return JSONObject(line.toString())
        if (line.size() > 100_000) throw IOException("Too long")
        line.write(next)
    }
}
