package com.sonicwave.sdk

import com.sonicwave.protocol.Command
import com.sonicwave.protocol.Event
import com.sonicwave.protocol.ProtocolCodec
import com.sonicwave.transport.BleWriteStamp
import com.sonicwave.transport.StampedBleLine
import java.util.concurrent.atomic.AtomicReference
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.async
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.mapNotNull
import kotlinx.coroutines.supervisorScope
import kotlinx.coroutines.withTimeoutOrNull

internal class DeviceCommandRejected(val reasonCode: String) : IllegalStateException("设备拒绝了命令：$reasonCode")

/** Matches replies to the connection and the exact command dispatched by the GATT writer. */
internal class TrackedCommandReplies(
    private val incoming: SharedFlow<StampedBleLine>,
    private val activeEpoch: () -> Long?,
    private val send: suspend (Command, Long, (BleWriteStamp) -> Unit) -> Unit,
) {
    suspend fun setFallStop(enabled: Boolean, epoch: Long, timeoutMs: Long): Event.FallStopProtection =
        await(
            Command.FallStopProtectionSet(enabled), epoch, timeoutMs,
            "FALL_STOP 在 ${timeoutMs}ms 内未收到设备确认",
        ) { event -> (event as? Event.FallStopProtection)?.takeIf { it.enabled == enabled } }

    suspend fun setLeaveProtection(enabled: Boolean, epoch: Long, timeoutMs: Long): Event.LeaveProtection =
        await(
            Command.LeaveProtectionSet(enabled), epoch, timeoutMs,
            "LEAVE_PROTECTION 在 ${timeoutMs}ms 内未收到设备确认",
        ) { event -> (event as? Event.LeaveProtection)?.takeIf { it.enabled == enabled } }

    suspend fun <T : Event> await(
        command: Command,
        expectedEpoch: Long,
        timeoutMs: Long,
        timeoutMessage: String,
        acceptsFailure: (Event) -> Boolean = { true },
        select: (Event) -> T?,
    ): T = supervisorScope {
        requireCurrentConnection(expectedEpoch)
        val requestWrite = AtomicReference<BleWriteStamp?>()
        // A device notification may arrive before Android completes the GATT write.
        val response = async(start = CoroutineStart.UNDISPATCHED) {
            incoming.mapNotNull { line ->
                if (!line.isFromCurrentRequest(expectedEpoch, activeEpoch()) ||
                    !line.followsWrite(requestWrite.get())
                ) return@mapNotNull null
                when (val event = ProtocolCodec.decode(line.line)) {
                    null -> null
                    is Event.Nack -> if (acceptsFailure(event)) throw DeviceCommandRejected(event.reason) else null
                    is Event.Error -> if (acceptsFailure(event)) error("设备报告错误：${event.reason}") else null
                    else -> select(event)
                }
            }.first()
        }
        try {
            send(command, expectedEpoch, requestWrite::set)
            val result = withTimeoutOrNull(timeoutMs) { response.await() }
            requireCurrentConnection(expectedEpoch)
            checkNotNull(result) { timeoutMessage }
        } finally {
            response.cancel()
        }
    }

    private fun requireCurrentConnection(epoch: Long) {
        check(epoch > 0 && activeEpoch() == epoch) { "设备已断开或切换，请重新读取设备状态" }
    }
}
