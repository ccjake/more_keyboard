package io.github.ccjake.morekeyboard

/**
 * `mk::sync` of the C++ core: the protocol that Windows uses too. Texts are
 * UTF-8 bytes. A handle belongs to one thread and is 0 after a failure.
 *
 * Every function that returns an output encodes it like this (numbers are
 * 4 bytes, big endian): length and bytes to send, then for every event 1 byte
 * for its kind (position in `mk::sync::Event::Kind`) and length and bytes of
 * text, peer id, peer name and data.
 */
internal object NativeSync {
    init {
        System.loadLibrary("morekeyboard")
    }

    /** Called during [start] and [receive] on the same thread. */
    fun interface KeyLookup {
        /** 32 bytes, or null. [kind] is a value of `mk::sync::KeyKind`. */
        fun key(deviceId: ByteArray, kind: Int): ByteArray?
    }

    external fun connect(
        selfId: ByteArray,
        selfName: ByteArray,
        identity: ByteArray,
        peerId: ByteArray,
        kind: Int,
        keys: KeyLookup,
        protocol: Int,
    ): Long
    external fun pair(selfId: ByteArray, selfName: ByteArray, identity: ByteArray, protocol: Int): Long
    external fun accept(
        selfId: ByteArray,
        selfName: ByteArray,
        identity: ByteArray,
        keys: KeyLookup,
        allowPairing: Boolean,
    ): Long
    external fun start(channel: Long): ByteArray
    external fun receive(channel: Long, data: ByteArray, size: Int): ByteArray
    external fun confirm(channel: Long, sameCode: Boolean): ByteArray
    external fun sendText(channel: Long, text: ByteArray): ByteArray
    external fun sendGroup(channel: Long, list: ByteArray): ByteArray
    external fun sendWords(channel: Long, message: ByteArray): ByteArray
    /** Sends the image that [onLocalImage] put into [gate], in parts: [sendImagePart] while [imagePending]. */
    external fun startImage(channel: Long, gate: Long): Boolean
    external fun imagePending(channel: Long): Boolean
    external fun sendImagePart(channel: Long): ByteArray
    /** Something newer was copied: ends unfinished images in both directions. */
    external fun dropImages(channel: Long)
    /** 2 to 4, or 0 until the channel is ready. Words need 3, images 4. */
    external fun protocol(channel: Long): Int
    external fun words(channel: Long): Boolean
    external fun silent(channel: Long): Boolean
    external fun destroy(channel: Long)

    external fun createGate(): Long
    /** [missed]: the ids of the members without a ready connection, one after the other. */
    external fun onLocal(gate: Long, text: ByteArray, sensitive: Boolean, missed: ByteArray): Boolean
    external fun onRemote(gate: Long, text: ByteArray): Boolean
    /** Empty, or the text copied here that [peer] missed while it was away. */
    external fun catchUp(gate: Long, peer: ByteArray): ByteArray
    /** A connection to [peer] ended just after a text was sent: [catchUp] gives the text again. */
    external fun lost(gate: Long, peer: ByteArray)
    external fun onLocalImage(gate: Long, image: ByteArray, missed: ByteArray): Boolean
    external fun onRemoteImage(gate: Long, image: ByteArray): Boolean
    /** True: [peer] missed the image that is in the gate, so [startImage]. */
    external fun catchUpImage(gate: Long, peer: ByteArray): Boolean
    external fun destroyGate(gate: Long)
}
