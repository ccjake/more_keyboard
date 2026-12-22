package io.github.ccjake.morekeyboard

/** [id]: 32 lower case hex digits, fixed for an installation. [name]: for display only. */
data class SyncDevice(val id: String, val name: String)

/** A device seen in the network. Nothing of it is proven. */
data class FoundDevice(val device: SyncDevice, val address: String, val port: Int)

/** All of these are called on the thread of the node and must return quickly. */
interface SyncCallbacks {
    /** Put it on the clipboard. */
    fun onText(text: String)
    /** The same for a PNG or JPEG. */
    fun onImage(image: ByteArray)
    /** Show the code; the user compares it with the other screen, then [SyncNode.answer]. */
    fun onCode(pairing: Long, code: String, peer: SyncDevice)
    /** Exactly once for every pairing that [SyncNode.pair] or [onCode] reported. */
    fun onPairingEnded(pairing: Long, success: Boolean)
    /** Paired or connected devices changed. */
    fun onDevicesChanged()
}
