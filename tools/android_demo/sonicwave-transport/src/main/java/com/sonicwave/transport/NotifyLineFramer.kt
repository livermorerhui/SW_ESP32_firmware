package com.sonicwave.transport

internal class NotifyLineFramer {
    private val buffer = StringBuilder()
    private var firstFragmentWrite: BleWriteStamp? = null

    fun append(chunk: String, epoch: Long, write: BleWriteStamp?): List<StampedBleLine> {
        if (chunk.isEmpty()) return emptyList()

        val completeLines = mutableListOf<StampedBleLine>()
        synchronized(buffer) {
            if (buffer.isEmpty()) firstFragmentWrite = write
            buffer.append(chunk)
            while (true) {
                val newlineIndex = buffer.indexOf("\n")
                if (newlineIndex < 0) break

                val line = buffer.substring(0, newlineIndex).trimEnd('\r')
                buffer.delete(0, newlineIndex + 1)
                if (line.isNotEmpty()) {
                    completeLines += StampedBleLine(epoch, line, firstFragmentWrite)
                }
                firstFragmentWrite = write
            }
        }
        return completeLines
    }

    fun clear() {
        synchronized(buffer) {
            buffer.clear()
            firstFragmentWrite = null
        }
    }
}
