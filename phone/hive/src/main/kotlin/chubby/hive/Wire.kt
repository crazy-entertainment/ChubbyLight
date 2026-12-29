package chubby.hive

import java.io.DataInputStream
import java.io.IOException
import java.net.InetSocketAddress
import java.net.Socket
import java.nio.ByteBuffer
import java.security.MessageDigest
import java.security.Principal
import java.security.PrivateKey
import java.security.PublicKey
import java.security.cert.CertificateException
import java.security.cert.X509Certificate
import javax.net.ssl.SSLContext
import javax.net.ssl.SSLEngine
import javax.net.ssl.SSLSocket
import javax.net.ssl.X509ExtendedKeyManager
import javax.net.ssl.X509ExtendedTrustManager

/**
 * How this phone talks to a PC of the Hive, see service/transport.cpp: TLS 1.3, each side with the certificate of its own key, and one question with one answer. The
 * encryption is Android's own. The phone only calls and never listens.
 */
internal class Wire(private val key: PrivateKey, private val certificate: X509Certificate) {
    /** The name of this phone in the Hive: what its key looks like from the outside. */
    val id = id(certificate.publicKey)

    /** Asks exactly this PC. Whoever else answers at that address is turned away before anything is said. */
    fun ask(address: String, port: Int, pc: String, question: ByteArray) = call(address, port, pc, question).let { (line, answer) -> line.close(); answer }

    /** The same, but the line stays open for whatever comes after the answer. */
    fun call(address: String, port: Int, pc: String, question: ByteArray): Pair<Socket, ByteArray> {
        if (question.size > LONGEST) throw IOException("Too long")
        val tls = SSLContext.getInstance("TLSv1.3").apply { init(arrayOf(Own()), arrayOf(Only(pc)), null) }
        val plain = Socket()
        try {
            // A PC that isn't there says nothing, and nobody should have to wait long for that.
            plain.connect(InetSocketAddress(address, port), PATIENCE / 2)
            plain.soTimeout = PATIENCE
            plain.tcpNoDelay = true
            val socket = tls.socketFactory.createSocket(plain, address, port, true) as SSLSocket
            socket.sslParameters = socket.sslParameters.apply {
                protocols = arrayOf("TLSv1.3")
                applicationProtocols = arrayOf(PROTOCOL)
            }
            socket.startHandshake()
            if (socket.applicationProtocol != PROTOCOL) throw IOException("This is no ChubbyLight")
            socket.outputStream.write(ByteBuffer.allocate(4 + question.size).putInt(question.size).put(question).array())
            val answers = DataInputStream(socket.inputStream)
            val size = answers.readInt()
            if (size !in 1..LONGEST) throw IOException("No valid answer")
            return socket to ByteArray(size).also(answers::readFully)
        } catch (error: Exception) {
            plain.close()
            throw error
        }
    }

    /** Shows our certificate to the PC that asks for it. */
    private inner class Own : X509ExtendedKeyManager() {
        override fun chooseClientAlias(types: Array<String>?, issuers: Array<Principal>?, socket: Socket?) = "own"
        override fun chooseEngineClientAlias(types: Array<String>?, issuers: Array<Principal>?, engine: SSLEngine?) = "own"
        override fun getClientAliases(type: String?, issuers: Array<Principal>?) = arrayOf("own")
        override fun getCertificateChain(alias: String?) = arrayOf(certificate)
        override fun getPrivateKey(alias: String?) = key
        override fun getServerAliases(type: String?, issuers: Array<Principal>?) = null
        override fun chooseServerAlias(type: String?, issuers: Array<Principal>?, socket: Socket?) = null
    }

    /** Trusts one PC, by its key. Certificates of the internet don't count here, and names and addresses don't either. */
    private class Only(private val pc: String) : X509ExtendedTrustManager() {
        private fun check(chain: Array<X509Certificate>) {
            if (chain.size != 1 || id(chain[0].publicKey) != pc) throw CertificateException("Another PC answered")
            chain[0].checkValidity()
        }
        override fun checkServerTrusted(chain: Array<X509Certificate>, type: String?) = check(chain)
        override fun checkServerTrusted(chain: Array<X509Certificate>, type: String?, socket: Socket?) = check(chain)
        override fun checkServerTrusted(chain: Array<X509Certificate>, type: String?, engine: SSLEngine?) = check(chain)
        override fun checkClientTrusted(chain: Array<X509Certificate>, type: String?) = throw CertificateException()
        override fun checkClientTrusted(chain: Array<X509Certificate>, type: String?, socket: Socket?) = throw CertificateException()
        override fun checkClientTrusted(chain: Array<X509Certificate>, type: String?, engine: SSLEngine?) = throw CertificateException()
        override fun getAcceptedIssuers() = arrayOf<X509Certificate>()
    }

    companion object {
        private const val PROTOCOL = "chubbylight-hive/2"
        private const val LONGEST = 4 * 1024 * 1024
        private const val PATIENCE = 5000

        fun id(key: PublicKey) = digest(key.encoded)
    }
}

/** How everyone and everything is named in a Hive. */
fun digest(bytes: ByteArray) = MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02X".format(it) }
