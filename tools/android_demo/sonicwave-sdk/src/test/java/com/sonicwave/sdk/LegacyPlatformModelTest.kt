package com.sonicwave.sdk

import com.sonicwave.protocol.Command
import com.sonicwave.protocol.Event
import com.sonicwave.protocol.PlatformModel
import com.sonicwave.protocol.ProtocolCodec
import com.sonicwave.transport.BleWriteStamp
import com.sonicwave.transport.StampedBleLine
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.yield
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertNull

class LegacyPlatformModelTest {
    private class Device {
        val link = 1L
        var active: Long? = link
        val lines = MutableSharedFlow<StampedBleLine>()
        val commands = mutableListOf<Command>()
        var write: BleWriteStamp? = null
        var beforeDispatch: suspend (Command) -> Unit = {}

        suspend fun reply(line: String, epoch: Long = link) = lines.emit(StampedBleLine(epoch, line, write))

        suspend fun set(model: PlatformModel, onSend: suspend (Command) -> Unit): Event.Capabilities {
            val replies = TrackedCommandReplies(lines, { active }) { command, epoch, dispatched ->
                assertEquals(link, epoch)
                beforeDispatch(command)
                write = BleWriteStamp((write?.sequence ?: 0L) + 1, ProtocolCodec.encode(command)).also(dispatched)
                commands.add(command)
                onSend(command)
            }
            return writeLegacyPlatformModel(model, link, replies, timeoutMs = 80)
        }
    }

    @Test
    fun eachDirectionRequiresDeviceAckThenFreshMatchingReadback() = runBlocking {
        val device = Device()
        for (model in listOf(PlatformModel.PLUS, PlatformModel.BASE)) {
            val flag = if (model == PlatformModel.PLUS) "1" else "0"
            val fields = "platform_model=${model.name},laser_installed=$flag"
            val set = Command.DeviceSetConfig(model, model == PlatformModel.PLUS)
            val verified = device.set(model) { command ->
                when (command) {
                    set -> {
                        device.reply("OK")
                        device.reply("ACK:CAP $fields,build=stale")
                        device.reply("ACK:DEVICE_CONFIG $fields")
                    }
                    Command.CapabilityQuery -> device.reply("ACK:CAP $fields,build=fresh")
                    else -> error("unexpected $command")
                }
            }
            assertEquals(model, verified.legacyPlatformModelOrNull())
            assertEquals("fresh", verified.values["BUILD"])
            assertEquals(listOf(set, Command.CapabilityQuery), device.commands)
            device.commands.clear()
        }
    }

    @Test
    fun oldCapFromWriteStageCannotConfirmReadback() = runBlocking {
        val device = Device()
        assertFailsWith<IllegalStateException> {
            device.set(PlatformModel.PLUS) { command ->
                if (command is Command.DeviceSetConfig) {
                    device.reply("ACK:DEVICE_CONFIG platform_model=PLUS,laser_installed=1")
                    device.reply("ACK:CAP platform_model=PLUS,laser_installed=1")
                }
            }
        }
        assertEquals(2, device.commands.size)
    }

    @Test
    fun oldAckOrCapDeliveredWhileGattWriteIsQueuedCannotCompleteStage() = runBlocking {
        val fields = "platform_model=BASE,laser_installed=0"
        val device = Device()
        val set = Command.DeviceSetConfig(PlatformModel.BASE, false)
        device.write = BleWriteStamp(10, ProtocolCodec.encode(set))
        device.beforeDispatch = { device.reply("ACK:DEVICE_CONFIG $fields") }
        assertFailsWith<IllegalStateException> { device.set(PlatformModel.BASE) {} }
        assertEquals(listOf<Command>(set), device.commands)

        device.commands.clear()
        device.beforeDispatch = { command ->
            if (command == Command.CapabilityQuery) device.reply("ACK:CAP $fields")
        }
        assertFailsWith<IllegalStateException> {
            device.set(PlatformModel.BASE) { command ->
                if (command == set) device.reply("ACK:DEVICE_CONFIG $fields")
            }
        }
        assertEquals(listOf(set, Command.CapabilityQuery), device.commands)
    }

    @Test
    fun genericAndUnrelatedAcksCannotStartReadback() = runBlocking {
        val device = Device()
        assertFailsWith<IllegalStateException> {
            device.set(PlatformModel.BASE) {
                device.reply("ACK:OK")
                device.reply("ACK:LEAVE_PROTECTION enabled=0")
                device.reply("ACK:CAP platform_model=BASE,laser_installed=0")
            }
        }
        assertEquals(listOf<Command>(Command.DeviceSetConfig(PlatformModel.BASE, false)), device.commands)
    }

    @Test
    fun anotherCapabilityQueryOnTheSameLinkCannotConfirmTheWrite() = runBlocking {
        val device = Device()
        assertFailsWith<IllegalStateException> {
            device.set(PlatformModel.PLUS) { command ->
                if (command is Command.DeviceSetConfig) {
                    device.reply("ACK:DEVICE_CONFIG platform_model=PLUS,laser_installed=1")
                } else {
                    val otherWrite = checkNotNull(device.write)
                    device.write = otherWrite.copy(sequence = otherWrite.sequence + 1)
                    device.reply("ACK:CAP platform_model=PLUS,laser_installed=1")
                }
            }
        }
        assertEquals(2, device.commands.size)
    }

    @Test
    fun mismatchedSetAckOrRejectionNeverTriggersRetry() = runBlocking {
        for (badAck in listOf("ACK:DEVICE_CONFIG platform_model=BASE,laser_installed=1", "NACK:INVALID_PARAM")) {
            val device = Device()
            assertFailsWith<IllegalStateException> {
                device.set(PlatformModel.PLUS) { device.reply(badAck) }
            }
            assertEquals(1, device.commands.size)
        }
    }

    @Test
    fun earlyRejectionDoesNotCancelTheInFlightGattWrite() = runBlocking {
        val device = Device()
        var writeCompleted = false
        assertFailsWith<IllegalStateException> {
            device.set(PlatformModel.BASE) {
                device.reply("NACK:INVALID_PARAM")
                yield()
                writeCompleted = true
            }
        }
        assertEquals(true, writeCompleted)
        assertEquals(1, device.commands.size)
    }

    @Test
    fun transportWriteTimeoutCanBeRecoveredByTheCallerWithoutAnotherSet() = runBlocking {
        val device = Device()
        val failure = assertFailsWith<IllegalStateException> {
            device.set(PlatformModel.BASE) { withTimeout(10) { awaitCancellation() } }
        }
        assertEquals("蓝牙写入确认超时，请重新读取型号", failure.message)
        assertEquals(1, device.commands.size)
    }

    @Test
    fun oppositeReadbackOrWrongLaserFlagIsAFailedWrite() = runBlocking {
        for (fields in listOf("platform_model=BASE,laser_installed=0", "platform_model=PLUS,laser_installed=0")) {
            val device = Device()
            assertFailsWith<IllegalStateException> {
                device.set(PlatformModel.PLUS) { command ->
                    if (command is Command.DeviceSetConfig) {
                        device.reply("ACK:DEVICE_CONFIG platform_model=PLUS,laser_installed=1")
                    } else {
                        device.reply("ACK:CAP $fields")
                    }
                }
            }
            assertEquals(2, device.commands.size)
        }
    }

    @Test
    fun oldSessionAckCannotStartReadbackAndNewSessionCannotFinishIt() = runBlocking {
        val oldAck = Device()
        assertFailsWith<IllegalStateException> {
            oldAck.set(PlatformModel.BASE) {
                oldAck.reply("ACK:DEVICE_CONFIG platform_model=BASE,laser_installed=0", epoch = 99L)
            }
        }
        assertEquals(1, oldAck.commands.size)

        for (nextLink in listOf(2L, null)) {
            val device = Device()
            assertFailsWith<IllegalStateException> {
                device.set(PlatformModel.BASE) { command ->
                    if (command is Command.DeviceSetConfig) {
                        device.reply("ACK:DEVICE_CONFIG platform_model=BASE,laser_installed=0")
                    } else {
                        device.active = nextLink
                        device.reply("ACK:CAP platform_model=BASE,laser_installed=0")
                    }
                }
            }
            assertEquals(2, device.commands.size)
        }
    }

    @Test
    fun unsupportedModelOrInactiveLinkSendsNothing() = runBlocking {
        val device = Device()
        assertFailsWith<IllegalArgumentException> { device.set(PlatformModel.PRO) { error("unexpected write") } }
        device.active = null
        assertFailsWith<IllegalStateException> { device.set(PlatformModel.PLUS) { error("unexpected write") } }
        assertEquals(emptyList(), device.commands)
    }

    @Test
    fun capRequiresRealAckAndBothFields() {
        for (line in listOf(
            "CAP:platform_model=PLUS,laser_installed=1",
            "ACK:CAP platform_model=PLUS,laser_available=1",
            "ACK:CAP platform_model=PRO,laser_installed=1",
            "ACK:CAP platform_model=BASE,laser_installed=1",
        )) {
            val event = ProtocolCodec.decode(line) as Event.Capabilities
            assertNull(event.legacyPlatformModelOrNull())
        }
    }
}
