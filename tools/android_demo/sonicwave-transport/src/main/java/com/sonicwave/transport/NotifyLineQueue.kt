package com.sonicwave.transport

import kotlinx.coroutines.channels.Channel

/** The GATT callback enqueues synchronously. Only one coroutine publishes complete lines. */
internal class NotifyLineQueue(capacity: Int = 128) {
    private val pending = Channel<StampedBleLine>(capacity)

    fun offer(line: StampedBleLine): Boolean = pending.trySend(line).isSuccess

    fun clear() {
        while (pending.tryReceive().isSuccess) { /* discard the retired connection */ }
    }

    suspend fun publishCurrent(isCurrent: (Long) -> Boolean, publish: suspend (StampedBleLine) -> Unit) {
        for (line in pending) {
            if (isCurrent(line.epoch)) publish(line)
        }
    }
}
