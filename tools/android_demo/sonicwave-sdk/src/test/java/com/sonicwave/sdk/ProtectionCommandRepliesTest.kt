package com.sonicwave.sdk

import com.sonicwave.protocol.Command
import com.sonicwave.protocol.Event
import com.sonicwave.protocol.ProtocolCodec
import com.sonicwave.transport.BleWriteStamp
import com.sonicwave.transport.StampedBleLine
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.runBlocking
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertTrue

class ProtectionCommandRepliesTest {
    private val epoch = 5L
    private val switches = listOf(
        Switch(Command.FallStopProtectionSet(true), "ACK:FALL_STOP", TrackedCommandReplies::setFallStop),
        Switch(Command.LeaveProtectionSet(true), "ACK:LEAVE_PROTECTION", TrackedCommandReplies::setLeaveProtection),
    )

    private data class Switch(
        val command: Command,
        val ack: String,
        val set: suspend (TrackedCommandReplies, Boolean, Long, Long) -> Event,
    )

    private suspend fun Switch.exercise(
        beforeDispatch: List<String> = emptyList(),
        afterDispatch: List<String> = emptyList(),
    ): Event {
        val incoming = MutableSharedFlow<StampedBleLine>()
        val wire = ProtocolCodec.encode(command)
        val previous = BleWriteStamp(8, wire)
        val current = BleWriteStamp(9, wire)
        val replies = TrackedCommandReplies(incoming, { epoch }) { sent, link, dispatch ->
            assertEquals(command, sent)
            assertEquals(epoch, link)
            for (line in beforeDispatch) incoming.emit(StampedBleLine(link, line, previous))
            dispatch(current)
            // The old notification was received on this link but published after dispatch.
            for (line in beforeDispatch) incoming.emit(StampedBleLine(link, line, previous))
            for (line in afterDispatch) incoming.emit(StampedBleLine(link, line, current))
        }
        return set(replies, true, epoch, 100L)
    }

    @Test
    fun staleRejectionAndWrongValueDoNotHideMatchingDeviceAck() = runBlocking {
        for (switch in switches) {
            val ack = "${switch.ack} enabled=1"
            val result = switch.exercise(
                beforeDispatch = listOf("NACK:BUSY"),
                afterDispatch = listOf("${switch.ack} enabled=0", ack),
            )
            assertEquals(ProtocolCodec.decode(ack), result)
        }
    }

    @Test
    fun staleSameValueCannotConfirmAnExplicitlyRejectedRequest() = runBlocking {
        for (switch in switches) {
            val error = assertFailsWith<IllegalStateException> {
                switch.exercise(
                    beforeDispatch = listOf("${switch.ack} enabled=1"),
                    afterDispatch = listOf("NACK:INVALID_PARAM"),
                )
            }
            assertTrue(error.message.orEmpty().contains("INVALID_PARAM"))
        }
    }

    @Test
    fun missingReplyTimesOutEvenWithPreviousMatchingAckAndGenericOk() = runBlocking {
        for (switch in switches) {
            val error = assertFailsWith<IllegalStateException> {
                switch.exercise(
                    beforeDispatch = listOf("${switch.ack} enabled=1"),
                    afterDispatch = listOf("ACK:OK"),
                )
            }
            assertTrue(error.message.orEmpty().contains("未收到设备确认"))
        }
    }
}
