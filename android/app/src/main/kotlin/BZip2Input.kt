package io.github.ccjake.morekeyboard

import java.io.IOException
import java.io.InputStream

/** Unpacks bzip2, which Android does not offer. The checksums inside are not checked: the caller has SHA-256. */
internal class BZip2Input(private val source: InputStream) : InputStream() {
    private val input = ByteArray(1 shl 16)
    private var inputAt = 0
    private var inputEnd = 0
    private var bits = 0L  // the lowest [bitCount] bits are waiting, the oldest on top
    private var bitCount = 0

    private var next = IntArray(0)  // of each byte of the block: the byte, and above it where to go on
    private var left = 0  // bytes of the block not taken yet
    private var at = 0
    private var last = -1
    private var same = 0
    private var repeat = 0  // copies of [last] still to give
    private var ended = false

    init {
        if (!startStream()) throw IOException("bzip2: empty")
    }

    override fun read(): Int {
        val one = ByteArray(1)
        return if (read(one, 0, 1) < 0) -1 else one[0].toInt() and 0xFF
    }

    override fun read(b: ByteArray, off: Int, len: Int): Int {
        if (len == 0) return 0
        var to = off
        val end = off + len
        while (to < end) {
            if (repeat > 0) {
                val n = minOf(repeat, end - to)
                b.fill(last.toByte(), to, to + n)
                repeat -= n
                to += n
                continue
            }
            if (left == 0) {
                if (to > off || ended || !readBlock()) break
                continue
            }
            val entry = next[at]
            at = entry ushr 8
            left--
            val value = entry and 0xFF
            if (same == 4) {  // after four equal bytes comes how many more there are
                repeat = value
                same = 0
                continue
            }
            if (value == last) same++ else same = 1
            last = value
            b[to++] = value.toByte()
        }
        return if (to == off) -1 else to - off
    }

    override fun close() = source.close()

    private fun fill(count: Int): Boolean {
        while (bitCount < count) {
            if (inputAt == inputEnd) {
                inputEnd = source.read(input)
                inputAt = 0
                if (inputEnd <= 0) {
                    inputEnd = 0
                    return false
                }
            }
            bits = (bits shl 8) or (input[inputAt++].toLong() and 0xFF)
            bitCount += 8
        }
        return true
    }

    private fun take(count: Int): Int {
        if (!fill(count)) throw IOException("bzip2: too short")
        bitCount -= count
        return ((bits ushr bitCount) and ((1L shl count) - 1)).toInt()
    }

    /** False at the end of the file. Some packers write several streams one after the other. */
    private fun startStream(): Boolean {
        bitCount -= bitCount % 8
        if (!fill(8)) return false
        if (take(24) != 0x425A68) throw IOException("bzip2: not bzip2")
        val level = take(8) - '0'.code
        if (level !in 1..9) throw IOException("bzip2: level")
        if (next.size < level * 100_000) next = IntArray(level * 100_000)
        return true
    }

    private fun readBlock(): Boolean {
        while (true) {
            val high = take(24)
            val low = take(24)
            take(32)  // checksum
            if (high == 0x314159 && low == 0x265359) break
            if (high != 0x177245 || low != 0x385090) throw IOException("bzip2: block")
            if (!startStream()) {
                ended = true
                return false
            }
        }
        if (take(1) != 0) throw IOException("bzip2: old format")
        val start = take(24)
        val counts = IntArray(256)
        val size = readSymbols(counts)
        if (start >= size) throw IOException("bzip2: start")
        // Undo the Burrows-Wheeler transform: link every byte to the one that follows it.
        var sum = 0
        for (i in 0..255) {
            val n = counts[i]
            counts[i] = sum
            sum += n
        }
        val next = next
        for (i in 0 until size) {
            val slot = counts[next[i] and 0xFF]++
            next[slot] = next[slot] or (i shl 8)
        }
        at = next[start] ushr 8
        left = size
        last = -1
        same = 0
        repeat = 0
        return true
    }

    /** One Huffman table: codes up to [FAST] bits by one look, longer ones bit by bit. */
    private class Table(lengths: IntArray) {
        val fast = ShortArray(1 shl FAST)  // symbol * 32 + length; 0: longer
        val limit = IntArray(MAX_LENGTH + 2) { -1 }
        val base = IntArray(MAX_LENGTH + 2)
        val symbols = IntArray(lengths.size)

        init {
            var code = 0
            var index = 0
            for (length in 1..MAX_LENGTH) {
                base[length] = index - code
                for (symbol in lengths.indices) {
                    if (lengths[symbol] != length) continue
                    symbols[index++] = symbol
                    if (length <= FAST) {
                        val from = code shl (FAST - length)
                        if (from + (1 shl (FAST - length)) > fast.size) throw IOException("bzip2: table")
                        fast.fill((symbol * 32 + length).toShort(), from, from + (1 shl (FAST - length)))
                    }
                    code++
                }
                limit[length] = code - 1
                code = code shl 1
            }
        }
    }

    private fun symbol(table: Table): Int {
        if (fill(FAST)) {
            val entry = table.fast[((bits ushr (bitCount - FAST)) and ((1L shl FAST) - 1)).toInt()].toInt()
            if (entry != 0) {
                bitCount -= entry and 31
                return entry shr 5
            }
        }
        var code = 0
        for (length in 1..MAX_LENGTH) {
            code = (code shl 1) or take(1)
            if (code <= table.limit[length]) {
                return table.symbols.getOrNull(code + table.base[length]) ?: throw IOException("bzip2: code")
            }
        }
        throw IOException("bzip2: code")
    }

    /** Reads the bytes of the block into the low bytes of [next]; how often each occurs goes to [counts]. */
    private fun readSymbols(counts: IntArray): Int {
        val front = IntArray(256)  // move to front
        var used = 0
        val groups = take(16)
        for (i in 0..15) {
            if (groups and (0x8000 shr i) == 0) continue
            val members = take(16)
            for (j in 0..15) if (members and (0x8000 shr j) != 0) front[used++] = i * 16 + j
        }
        if (used == 0) throw IOException("bzip2: no symbols")
        val tableCount = take(3)
        val selectorCount = take(15)
        if (tableCount !in 2..6 || selectorCount == 0) throw IOException("bzip2: tables")
        val order = IntArray(tableCount) { it }
        val selectors = IntArray(selectorCount) {
            var j = 0
            while (take(1) == 1) if (++j >= tableCount) throw IOException("bzip2: selector")
            val chosen = order[j]
            for (k in j downTo 1) order[k] = order[k - 1]
            order[0] = chosen
            chosen
        }
        val end = used + 1
        val tables = Array(tableCount) {
            var length = take(5)
            Table(IntArray(end + 1) {
                while (take(1) == 1) length += if (take(1) == 0) 1 else -1
                if (length !in 1..MAX_LENGTH) throw IOException("bzip2: length")
                length
            })
        }
        val next = next
        var size = 0
        var group = 0
        var inGroup = 0
        var table = tables[0]
        var run = 0
        var runBit = 1
        while (true) {
            if (inGroup == 0) {
                if (group >= selectorCount) throw IOException("bzip2: selectors")
                table = tables[selectors[group++]]
                inGroup = 50
            }
            inGroup--
            val symbol = symbol(table)
            if (symbol <= 1) {  // the length of a run, in digits 1 and 2
                if (runBit > next.size) throw IOException("bzip2: run")
                run += runBit shl symbol
                runBit = runBit shl 1
                continue
            }
            if (run > 0) {
                if (size + run > next.size) throw IOException("bzip2: too long")
                next.fill(front[0], size, size + run)
                counts[front[0]] += run
                size += run
                run = 0
                runBit = 1
            }
            if (symbol == end) return size
            if (size >= next.size) throw IOException("bzip2: too long")
            val value = front[symbol - 1]
            System.arraycopy(front, 0, front, 1, symbol - 1)
            front[0] = value
            counts[value]++
            next[size++] = value
        }
    }

    private companion object {
        const val FAST = 10
        const val MAX_LENGTH = 20
    }
}
