package com.sonicwave.sdk

import com.sonicwave.protocol.Command
import com.sonicwave.protocol.PlatformModel
import com.sonicwave.protocol.ProtocolCodec
import com.sonicwave.protocol.StoredModel
import com.sonicwave.transport.BleWriteStamp
import com.sonicwave.transport.StampedBleLine
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.runBlocking
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertFalse
import kotlin.test.assertNull
import kotlin.test.assertTrue

class DeviceModelMaintenanceTest {
    private class Link(vararg scriptedReplies: String?) {
        var epoch = 1L
        val writes = mutableListOf<Command>()
        private val notifications = MutableSharedFlow<StampedBleLine>()
        val api = DeviceModelMaintenance(TrackedCommandReplies(notifications, { epoch }) { command, requestEpoch, dispatch ->
            val stamp = BleWriteStamp(writes.size.toLong() + 1L, ProtocolCodec.encode(command))
            val response = scriptedReplies[writes.size]
            writes += command
            dispatch(stamp)
            if (response != null) {
                notifications.emit(StampedBleLine(requestEpoch + 1, "NACK:INVALID_PARAM", stamp))
                notifications.emit(StampedBleLine(requestEpoch, "NACK:UNKNOWN_CMD", stamp.copy(sequence = 0)))
                val otherOp = if (command is Command.DeviceSetModel) "GET" else "SET"
                notifications.emit(StampedBleLine(requestEpoch, "NACK:DEVICE_MODEL op=$otherOp reason=READ_FAILED", stamp))
                notifications.emit(StampedBleLine(requestEpoch, response, stamp))
            }
        }, timeoutMs = 150)
    }

    @Test fun securityZeroAndIndependentErrorsRemainDistinct() = runBlocking {
        val link = Link("ACK:DEVICE_INFO fw=SW-ESP32-1.1.5 app_sv=0 config_ns=READ_FAILED model_repair=1",
            "ACK:DEVICE_MODEL op=GET active=READ_FAILED legacy=BASE slot0=ABSENT slot1=PLUS sync=0 laser_state=INVALID")
        val result = link.api.read(link.epoch, "previous CAP")
        assertTrue(result.repairSupported)
        assertEquals("SW-ESP32-1.1.5", result.firmware.value)
        assertEquals("0", result.security.value)
        assertEquals(DeviceReadStatus.FAILED, result.namespace.status)
        assertEquals(StoredModel.ABSENT, result.records?.slot0)
        assertEquals(StoredModel.READ_FAILED, result.records?.active)
        assertEquals(false, result.records?.synchronized)
    }

    @Test fun oldFirmwareRequiresExplicitRejectionAndIndependentSecurityReply() = runBlocking {
        val link = Link("NACK:INVALID_PARAM", "ACK:DEVICE_SECURITY v=1 app_sv=0 efuse_sv=4 floor_sv=4 app_gate=0")
        val result = link.api.read(link.epoch, "1.1.2")
        assertEquals(listOf(Command.DeviceInfoQuery, Command.DeviceSecurityQuery), link.writes)
        assertEquals(DeviceReadStatus.UNSUPPORTED, result.recordStatus)
        assertEquals(DeviceReadStatus.UNSUPPORTED, result.namespace.status)
        assertEquals("0", result.security.value)
        assertFalse(result.repairSupported)
        assertNull(result.records)
    }

    @Test fun silenceOrBadDataDoesNotBecomeUnsupportedOrAbsent() = runBlocking {
        for (reply in listOf(null, "ACK:DEVICE_INFO fw=1.1.5 app_sv=-1 config_ns=device_cfg")) {
            val link = Link(reply, "NACK:DEVICE_MODEL op=GET reason=READ_FAILED")
            val result = link.api.read(link.epoch, null)
            assertEquals(listOf(Command.DeviceInfoQuery, Command.DeviceModelQuery), link.writes)
            assertNull(result.records)
            assertEquals(DeviceReadStatus.FAILED, result.recordStatus)
            assertEquals(DeviceReadStatus.FAILED, result.security.status)
            if (reply == null) {
                assertEquals(DeviceReadStatus.FAILED, result.namespace.status)
            } else {
                assertEquals("1.1.5", result.firmware.value)
                assertEquals("device_cfg", result.namespace.value)
            }
        }
    }

    @Test fun resetOrSetNeedsSeparateMatchingDurableReadback() = runBlocking {
        for ((model, reset) in listOf(PlatformModel.BASE to true, PlatformModel.PLUS to false)) {
            val op = if (reset) "RESET" else "SET"
            val link = Link("ACK:DEVICE_MODEL op=$op platform_model=$model",
                "ACK:DEVICE_MODEL op=GET active=$model legacy=$model slot0=$model slot1=$model sync=1")
            assertTrue(link.api.writeAndReadBack(link.epoch, model, reset).confirms(model))
            assertEquals(if (reset) Command.DeviceResetModel else Command.DeviceSetModel(model), link.writes.first())
            assertEquals(Command.DeviceModelQuery, link.writes.last())
        }
        for (record in listOf("active=PLUS legacy=BASE slot0=PLUS slot1=PLUS sync=0",
            "active=PLUS legacy=BASE slot0=PLUS slot1=PLUS sync=1",
            "active=PLUS legacy=PLUS slot1=PLUS sync=1")) {
            val link = Link("ACK:DEVICE_MODEL op=SET platform_model=PLUS", "ACK:DEVICE_MODEL op=GET $record")
            assertFailsWith<IllegalStateException> { link.api.writeAndReadBack(link.epoch, PlatformModel.PLUS, false) }
            assertEquals(2, link.writes.size)
        }
    }
}
