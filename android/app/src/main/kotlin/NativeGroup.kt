package io.github.ccjake.morekeyboard

/**
 * `mk::sync::Group` of the C++ core. Nothing is kept on the native side: every
 * function gets the state (`Group::save`) and returns a new one. The state
 * contains the private key. Null stands for a failure or for "no change".
 * Numbers in results are 4 bytes, big endian; texts are UTF-8.
 */
internal object NativeGroup {
    init {
        System.loadLibrary("morekeyboard")
    }

    external fun create(id: ByteArray, name: ByteArray): ByteArray?

    /** The same state in the current format; null if it is damaged. */
    external fun load(stored: ByteArray): ByteArray?

    /** Length and bytes of: own id, own name, own identity, then id and name of every member. */
    external fun devices(state: ByteArray): ByteArray?
    external fun key(state: ByteArray, id: ByteArray, kind: Int): ByteArray?
    external fun keyKind(state: ByteArray, id: ByteArray): Int
    external fun joined(state: ByteArray, id: ByteArray, name: ByteArray, identity: ByteArray): ByteArray?
    external fun seen(state: ByteArray, id: ByteArray, name: ByteArray, identity: ByteArray): ByteArray?
    external fun remove(state: ByteArray, id: ByteArray): ByteArray?

    /** Length and bytes of the list for the others, then the new state. */
    external fun leave(state: ByteArray): ByteArray?
    external fun list(state: ByteArray): ByteArray?

    /** Null: invalid. Else 1 byte (1: changed, 2: left, 0: nothing), then the new state. */
    external fun merge(state: ByteArray, from: ByteArray, list: ByteArray): ByteArray?
}
