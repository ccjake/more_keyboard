package io.github.ccjake.morekeyboard

/** `mk::UserWords` of the C++ core. A handle is 0 after a failure. Texts are UTF-8 bytes. */
internal object NativeWords {
    init {
        System.loadLibrary("morekeyboard")
    }

    external fun create(selfId: ByteArray): Long

    /** 0 if the stored bytes are damaged or [selfId] is not valid. */
    external fun load(selfId: ByteArray, stored: ByteArray): Long

    external fun save(words: Long): ByteArray?

    external fun learn(words: Long, lang: Int, code: ByteArray, text: ByteArray, nowMs: Long): Boolean

    external fun remove(words: Long, lang: Int, code: ByteArray, text: ByteArray, nowMs: Long): Boolean

    /** Removes the learned words; the phrases stay. */
    external fun forgetLearned(words: Long, nowMs: Long): Boolean

    /** Removes the phrases; the learned words stay. */
    external fun removeAllPhrases(words: Long, nowMs: Long): Boolean

    /** [typed] as the code of a phrase, in lower case. Empty if it cannot be one. */
    external fun phraseCode(typed: ByteArray): ByteArray?

    external fun validPhraseText(text: ByteArray): Boolean

    /** [code] as in the key of a phrase: "=" and the code. */
    external fun addPhrase(words: Long, code: ByteArray, text: ByteArray, nowMs: Long): Boolean

    /** Code, text, code, text … newest first. Same encoding as [liveTexts]. */
    external fun phrases(words: Long): ByteArray?

    /** Count, then length and bytes of every live text. Numbers are 4 bytes, big endian. */
    external fun liveTexts(words: Long): ByteArray?

    external fun removed(words: Long, lang: Int, code: ByteArray, text: ByteArray): Boolean

    /** Null when there is nothing to send. */
    external fun pending(words: Long, peer: ByteArray): ByteArray?

    /** 1 byte valid, 1 byte changed, then length and bytes of the reply. */
    external fun receive(words: Long, peer: ByteArray, message: ByteArray): ByteArray?

    external fun forget(words: Long, peer: ByteArray): Boolean

    external fun applyToEngine(words: Long, engine: Long): Boolean

    external fun clearEngine(engine: Long): Boolean

    external fun destroy(words: Long)
}
