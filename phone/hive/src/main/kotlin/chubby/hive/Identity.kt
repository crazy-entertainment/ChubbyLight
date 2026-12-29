package chubby.hive

import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.math.BigInteger
import java.security.KeyPairGenerator
import java.security.KeyStore
import java.security.PrivateKey
import java.security.cert.X509Certificate
import java.security.spec.ECGenParameterSpec
import java.util.Calendar
import java.util.Date
import javax.security.auth.x500.X500Principal

/** The key that makes this phone a member of its Hive. It is made and used inside of Android's key store, on most phones a chip of its own, and nobody can copy it. */
internal object Identity {
    private const val STORE = "AndroidKeyStore"
    private val store get() = KeyStore.getInstance(STORE).apply { load(null) }

    fun open(name: String): Wire {
        if (!store.containsAlias(name)) make(name)
        return store.let { Wire(it.getKey(name, null) as PrivateKey, it.getCertificate(name) as X509Certificate) }
    }

    /** The phone becomes a stranger to its Hive. */
    fun forget(name: String) = store.deleteEntry(name)

    private fun make(name: String) {
        val rules = KeyGenParameterSpec.Builder(name, KeyProperties.PURPOSE_SIGN)
            .setAlgorithmParameterSpec(ECGenParameterSpec("secp256r1"))
            // TLS hands over a digest that it has already made.
            .setDigests(KeyProperties.DIGEST_NONE, KeyProperties.DIGEST_SHA256)
            .setCertificateSubject(X500Principal("CN=ChubbyLight"))
            .setCertificateSerialNumber(BigInteger.ONE)
            // The clock of a PC may be a little behind.
            .setCertificateNotBefore(Date(System.currentTimeMillis() - 86_400_000))
            .setCertificateNotAfter(Calendar.getInstance().apply { add(Calendar.YEAR, 30) }.time)
            .build()
        KeyPairGenerator.getInstance(KeyProperties.KEY_ALGORITHM_EC, STORE).apply { initialize(rules) }.generateKeyPair()
    }
}
