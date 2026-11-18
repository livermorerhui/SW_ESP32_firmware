package com.sonicwave.sdk

import com.sonicwave.protocol.Command
import com.sonicwave.protocol.Event
import com.sonicwave.protocol.PlatformModel
import kotlinx.coroutines.TimeoutCancellationException
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive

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
    replies: TrackedCommandReplies,
    timeoutMs: Long = 1_500,
): Event.Capabilities {
    require(model == PlatformModel.BASE || model == PlatformModel.PLUS) { "只支持 Base 和 Plus" }
    val laserInstalled = model == PlatformModel.PLUS

    try {
        replies.await(Command.DeviceSetConfig(model, laserInstalled), expectedEpoch, timeoutMs, "未收到设备的型号写入确认") { event ->
            (event as? Event.DeviceConfig)?.also {
                check(it.platformModel == model && it.laserInstalled == laserInstalled) {
                    "设备确认的型号或激光设置与选择不一致"
                }
            }
        }
        return replies.await(Command.CapabilityQuery, expectedEpoch, timeoutMs, "设备未返回保存后的型号") { event ->
            (event as? Event.Capabilities)?.also {
                check(it.legacyPlatformModelOrNull() == model) { "读回的型号或激光设置与选择不一致" }
            }
        }
    } catch (timeout: TimeoutCancellationException) {
        // A GATT write timeout can follow a successful SET. The caller needs a read-only recovery.
        currentCoroutineContext().ensureActive()
        throw IllegalStateException("蓝牙写入确认超时，请重新读取型号", timeout)
    }
}
