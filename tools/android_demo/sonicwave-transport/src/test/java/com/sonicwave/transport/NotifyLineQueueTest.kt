package com.sonicwave.transport

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class NotifyLineQueueTest {
    @Test
    fun fragmentedAndMultiLineNotificationsKeepWireOrderAndFirstFragmentStamp() = runBlocking {
        val framer = NotifyLineFramer()
        val queue = NotifyLineQueue()
        val before = BleWriteStamp(1, "CAP?")
        val after = BleWriteStamp(2, "DEVICE:GET_CONFIG")
        val expected = listOf(
            StampedBleLine(5, "ACK:CAP fw=1", before),
            StampedBleLine(5, "NACK:INVALID_PARAM", after),
            StampedBleLine(5, "EVT:STATE ARMED", after),
        )
        fun notify(chunk: String, write: BleWriteStamp) {
            framer.append(chunk, epoch = 5L, write).forEach { assertTrue(queue.offer(it)) }
        }
        notify("ACK:CAP", before)
        notify(" fw=1\r\nNACK:INVALID_PARAM\nEVT:STATE ", after)
        notify("ARMED\n", after)
        val received = mutableListOf<StampedBleLine>()
        val done = CompletableDeferred<Unit>()
        val publisher = launch {
            queue.publishCurrent({ it == 5L }) {
                received.add(it)
                if (received.size == expected.size) done.complete(Unit)
            }
        }
        withTimeout(1_000L) { done.await() }
        publisher.cancelAndJoin()
        assertEquals(expected, received)
    }

    @Test
    fun saturatedQueueRejectsWithoutOverwritingAndReconnectRetiresOldEpoch() = runBlocking {
        val queue = NotifyLineQueue(capacity = 2)
        val stale = StampedBleLine(1, "ACK:CAP")
        assertTrue(queue.offer(stale))
        assertTrue(queue.offer(stale))
        assertFalse(queue.offer(StampedBleLine(1, "NACK:INVALID_PARAM")))
        queue.clear()
        val next = StampedBleLine(2, "ACK:CAP fw=new")
        assertTrue(queue.offer(stale))
        assertTrue(queue.offer(next))
        val received = mutableListOf<StampedBleLine>()
        val done = CompletableDeferred<Unit>()
        val publisher = launch {
            queue.publishCurrent({ it == 2L }) {
                received.add(it)
                done.complete(Unit)
            }
        }
        withTimeout(1_000L) { done.await() }
        publisher.cancelAndJoin()
        assertEquals(listOf(next), received)
    }
}
