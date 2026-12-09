package com.sonicwave.sdk

import com.sonicwave.protocol.Command
import com.sonicwave.protocol.Event
import com.sonicwave.protocol.PlatformModel
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.TimeoutCancellationException
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive

enum class DeviceReadStatus { READING, VALUE, UNSUPPORTED, FAILED }

data class DeviceField(val value: String? = null, val status: DeviceReadStatus = DeviceReadStatus.READING) {
    companion object {
        fun reported(value: String?) = DeviceField(value, if (value == null) DeviceReadStatus.FAILED else DeviceReadStatus.VALUE)
    }
}

/** Per-connection results. A missing record can only be reported by an actual MODEL GET. */
data class ModelMaintenanceState(
    val firmware: DeviceField = DeviceField(),
    val security: DeviceField = DeviceField(),
    val namespace: DeviceField = DeviceField(),
    val recordStatus: DeviceReadStatus = DeviceReadStatus.READING,
    val records: Event.ModelRecords? = null,
    val repairSupported: Boolean = false,
    val reading: Boolean = false,
)

class DeviceModelMaintenance internal constructor(
    private val replies: TrackedCommandReplies, private val timeoutMs: Long = 2_000L,
) {

    private suspend inline fun <reified T : Event> query(
        command: Command, epoch: Long, crossinline matches: (T) -> Boolean = { true },
    ): T = replies.await(command, epoch, timeoutMs, "设备回读超时", { acceptsFailure(command, it) }) { event ->
        (event as? T)?.takeIf { matches(it) }
    }

    // An older SET NACK can arrive after the GET was dispatched. The operation on a
    // tagged reply must agree with the request as well as the connection/write fence.
    private fun acceptsFailure(command: Command, event: Event): Boolean {
        val family = when (command) {
            Command.DeviceInfoQuery -> "DEVICE_INFO"
            Command.DeviceSecurityQuery -> "DEVICE_SECURITY"
            else -> "DEVICE_MODEL"
        }
        if (event is Event.Error) {
            return !event.reason.startsWith("MALFORMED_") || event.reason == "MALFORMED_$family"
        }
        val reason = (event as Event.Nack).reason
        if (!reason.startsWith("DEVICE_")) return !reason.contains(' ')
        if (command == Command.DeviceSecurityQuery && reason == "DEVICE_SECURITY_UNAVAILABLE") return true
        if (reason.substringBefore(' ') != family) return false
        val op = when (command) {
            Command.DeviceModelQuery -> "GET"
            Command.DeviceResetModel -> "RESET"
            is Command.DeviceSetModel -> "SET"
            else -> return true
        }
        return reason.split(' ').contains("op=$op")
    }

    private suspend fun failure(error: Exception): DeviceReadStatus {
        currentCoroutineContext().ensureActive()
        if (error is CancellationException && error !is TimeoutCancellationException) throw error
        return if (error is DeviceCommandRejected && error.reasonCode in setOf("UNKNOWN_CMD", "INVALID_PARAM")) {
            DeviceReadStatus.UNSUPPORTED
        } else DeviceReadStatus.FAILED
    }

    suspend fun read(epoch: Long, capFirmware: String?): ModelMaintenanceState {
        var state = ModelMaintenanceState(firmware = DeviceField.reported(capFirmware))
        try {
            val info = query<Event.DeviceInfo>(Command.DeviceInfoQuery, epoch)
            state = state.copy(
                firmware = DeviceField.reported(info.firmware ?: capFirmware),
                security = DeviceField.reported(info.appSecurityVersion?.toString()),
                namespace = DeviceField.reported(info.parameterNamespace),
                repairSupported = info.modelRepairSupported,
            )
        } catch (error: Exception) {
            val status = failure(error)
            state = state.copy(namespace = DeviceField(status = status), security = DeviceField(status = status))
            if (status == DeviceReadStatus.UNSUPPORTED) {
                val security = try {
                    DeviceField.reported(query<Event.DeviceSecurity>(Command.DeviceSecurityQuery, epoch).appSecurityVersion.toString())
                } catch (securityError: Exception) {
                    DeviceField(status = failure(securityError))
                }
                return state.copy(security = security, recordStatus = DeviceReadStatus.UNSUPPORTED)
            }
        }
        return refreshRecords(epoch, state)
    }

    suspend fun refreshRecords(epoch: Long, state: ModelMaintenanceState): ModelMaintenanceState =
        try {
            val records = readRecords(epoch)
            state.copy(records = records, recordStatus = DeviceReadStatus.VALUE, repairSupported = true)
        } catch (error: Exception) {
            state.copy(records = null, recordStatus = failure(error))
        }

    private suspend fun readRecords(epoch: Long): Event.ModelRecords = query(Command.DeviceModelQuery, epoch)

    suspend fun writeAndReadBack(epoch: Long, target: PlatformModel, reset: Boolean): Event.ModelRecords {
        require(target == PlatformModel.BASE || target == PlatformModel.PLUS)
        require(!reset || target == PlatformModel.BASE)
        val op = if (reset) "RESET" else "SET"
        val command = if (reset) Command.DeviceResetModel else Command.DeviceSetModel(target)
        query<Event.ModelWriteAck>(command, epoch) { it.operation == op && it.model == target }
        return readRecords(epoch).also { check(it.confirms(target)) { "设备型号与兼容记录尚未全部确认" } }
    }
}
