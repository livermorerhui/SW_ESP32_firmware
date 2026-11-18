package com.sonicwave.sdk

import com.sonicwave.protocol.Command
import com.sonicwave.protocol.Event
import com.sonicwave.protocol.PlatformModel
import com.sonicwave.protocol.ProtocolCodec
import com.sonicwave.transport.BleWriteStamp
import com.sonicwave.transport.StampedBleLine
import java.util.concurrent.atomic.AtomicReference
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.TimeoutCancellationException
import kotlinx.coroutines.async
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.mapNotNull
import kotlinx.coroutines.supervisorScope
import kotlinx.coroutines.withTimeoutOrNull

/** A legacy CAP describes a writable model only when the stored laser flag agrees. */
fun Event.Capabilities.legacyPlatformModelOrNull(): PlatformModel? {
    if (!raw.startsWith("ACK:CAP ", ignoreCase = true)) return null
    return when (values["PLATFORM_MODEL"]?.uppercase()) {
        "BASE" -> PlatformModel.BASE.takeIf { values["LASER_INSTALLED"] == "0" }
        "PLUS" -> PlatformModel.PLUS.takeIf { values["LASER_INSTALLED"] == "1" }
        else -> null
    }
}

internal suspend fun writeLegacyPlatformModel(
    model: PlatformModel,
    expectedEpoch: Long,
    incoming: SharedFlow<StampedBleLine>,
    activeEpoch: () -> Long?,
    send: suspend (Command, Long, (BleWriteStamp) -> Unit) -> Unit,
    timeoutMs: Long = 1_500,
): Event.Capabilities {
    require(model == PlatformModel.BASE || model == PlatformModel.PLUS) { "只支持 Base 和 Plus" }
    val laserInstalled = model == PlatformModel.PLUS

    fun requireCurrentConnection() {
        check(expectedEpoch > 0 && activeEpoch() == expectedEpoch) { "设备已断开或切换，请重新读取型号" }
    }

    suspend fun <T : Event> exchange(command: Command, timeoutMessage: String, select: (Event) -> T?): T =
        supervisorScope {
            requireCurrentConnection()
            val requestWrite = AtomicReference<BleWriteStamp?>()
            // Each stage gets a fresh subscription on the transport's non-replaying flow.
            val response = async(start = CoroutineStart.UNDISPATCHED) {
                incoming.mapNotNull { line ->
                    if (!line.isFromCurrentRequest(expectedEpoch, activeEpoch())) return@mapNotNull null
                    if (!line.followsWrite(requestWrite.get())) return@mapNotNull null
                    when (val event = ProtocolCodec.decode(line.line)) {
                        null -> null
                        is Event.Nack -> error("设备拒绝了命令：${event.reason}")
                        is Event.Error -> error("设备报告错误：${event.reason}")
                        else -> select(event)
                    }
                }.first()
            }
            try {
                send(command, expectedEpoch, requestWrite::set)
                val result = withTimeoutOrNull(timeoutMs) { response.await() }
                requireCurrentConnection()
                checkNotNull(result) { timeoutMessage }
            } catch (timeout: TimeoutCancellationException) {
                // A GATT write callback timeout is an uncertain device result; the caller can re-read.
                currentCoroutineContext().ensureActive()
                throw IllegalStateException("蓝牙写入确认超时，请重新读取型号", timeout)
            } finally {
                response.cancel()
            }
        }

    exchange(Command.DeviceSetConfig(model, laserInstalled), "未收到设备的型号写入确认") { event ->
        (event as? Event.DeviceConfig)?.also {
            check(it.platformModel == model && it.laserInstalled == laserInstalled) {
                "设备确认的型号或激光设置与选择不一致"
            }
        }
    }
    return exchange(Command.CapabilityQuery, "设备未返回保存后的型号") { event ->
        (event as? Event.Capabilities)?.also {
            check(it.legacyPlatformModelOrNull() == model) { "读回的型号或激光设置与选择不一致" }
        }
    }
}
