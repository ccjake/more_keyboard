package io.github.ccjake.morekeyboard

import java.math.BigInteger
import java.security.AlgorithmParameters
import java.security.KeyFactory
import java.security.KeyPairGenerator
import java.security.MessageDigest
import java.security.SecureRandom
import java.security.interfaces.ECPublicKey
import java.security.spec.ECFieldFp
import java.security.spec.ECGenParameterSpec
import java.security.spec.ECParameterSpec
import java.security.spec.ECPoint
import java.security.spec.ECPublicKeySpec
import java.security.spec.PKCS8EncodedKeySpec
import javax.crypto.Cipher
import javax.crypto.KeyAgreement
import javax.crypto.Mac
import javax.crypto.spec.GCMParameterSpec
import javax.crypto.spec.SecretKeySpec

/**
 * `mk::sync::Crypto` with the libraries of the system, called from C++ through
 * JNI. Null stands for a failure; nothing is thrown.
 */
internal object SyncCrypto {
    private val random = SecureRandom()
    private val curve: ECParameterSpec by lazy {
        AlgorithmParameters.getInstance("EC").run {
            init(ECGenParameterSpec("secp256r1"))
            getParameterSpec(ECParameterSpec::class.java)
        }
    }

    private inline fun <T> orNull(block: () -> T?): T? = try {
        block()
    } catch (_: Exception) {
        null
    }

    @JvmStatic
    fun random(size: Int): ByteArray? = orNull { ByteArray(size).also(random::nextBytes) }

    @JvmStatic
    fun sha256(data: ByteArray): ByteArray? = orNull { MessageDigest.getInstance("SHA-256").digest(data) }

    @JvmStatic
    fun hmacSha256(key: ByteArray, data: ByteArray): ByteArray? = orNull {
        // An empty key is not allowed here. HMAC pads keys with zeros, so this is the same key.
        val padded = if (key.isEmpty()) ByteArray(1) else key
        Mac.getInstance("HmacSHA256").run {
            init(SecretKeySpec(padded, "HmacSHA256"))
            doFinal(data)
        }
    }

    /** The private key (PKCS #8) and the public key (65 bytes). */
    @JvmStatic
    fun generateKeyPair(): Array<ByteArray>? = orNull {
        val pair = KeyPairGenerator.getInstance("EC").run {
            initialize(ECGenParameterSpec("secp256r1"), random)
            generateKeyPair()
        }
        val point = (pair.public as ECPublicKey).w
        arrayOf(pair.private.encoded, byteArrayOf(4) + fixed(point.affineX) + fixed(point.affineY))
    }

    @JvmStatic
    fun agree(privateKey: ByteArray, peerPublic: ByteArray): ByteArray? = orNull {
        if (peerPublic.size != 65 || peerPublic[0] != 4.toByte()) return null
        val x = BigInteger(1, peerPublic.copyOfRange(1, 33))
        val y = BigInteger(1, peerPublic.copyOfRange(33, 65))
        if (!onCurve(x, y)) return null
        val factory = KeyFactory.getInstance("EC")
        KeyAgreement.getInstance("ECDH").run {
            init(factory.generatePrivate(PKCS8EncodedKeySpec(privateKey)))
            doPhase(factory.generatePublic(ECPublicKeySpec(ECPoint(x, y), curve)), true)
            generateSecret().takeIf { it.size == 32 }
        }
    }

    @JvmStatic
    fun seal(key: ByteArray, nonce: ByteArray, extra: ByteArray, plain: ByteArray): ByteArray? =
        gcm(Cipher.ENCRYPT_MODE, key, nonce, extra, plain)

    @JvmStatic
    fun open(key: ByteArray, nonce: ByteArray, extra: ByteArray, sealed: ByteArray): ByteArray? =
        gcm(Cipher.DECRYPT_MODE, key, nonce, extra, sealed)

    private fun gcm(mode: Int, key: ByteArray, nonce: ByteArray, extra: ByteArray, data: ByteArray) = orNull {
        if (key.size != 32 || nonce.size != 12) return null
        Cipher.getInstance("AES/GCM/NoPadding").run {
            init(mode, SecretKeySpec(key, "AES"), GCMParameterSpec(128, nonce))
            updateAAD(extra)
            doFinal(data)
        }
    }

    /** Not every provider checks this itself. */
    private fun onCurve(x: BigInteger, y: BigInteger): Boolean {
        val p = (curve.curve.field as ECFieldFp).p
        if (x >= p || y >= p) return false
        val right = (x.pow(3) + curve.curve.a * x + curve.curve.b).mod(p)
        return (y * y).mod(p) == right
    }

    private fun fixed(value: BigInteger): ByteArray {
        val bytes = value.toByteArray()
        return when {
            bytes.size == 32 -> bytes
            bytes.size > 32 -> bytes.copyOfRange(bytes.size - 32, bytes.size)
            else -> ByteArray(32 - bytes.size) + bytes
        }
    }
}
