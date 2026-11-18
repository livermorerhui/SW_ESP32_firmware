package com.sonicwave.demo

import com.sonicwave.protocol.Event
import com.sonicwave.protocol.PlatformModel
import com.sonicwave.protocol.ProtocolCodec
import com.sonicwave.transport.BleWriteStamp
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class DeviceModelDiscoveryTest {
    private val epoch = 7L
    private val capWrite = BleWriteStamp(9, "CAP?")
    private val getWrite = BleWriteStamp(10, "DEVICE:GET_CONFIG")
    private val idWrite = BleWriteStamp(11, "DEVICE:IDENTITY?")
    private val discovery = DeviceModelDiscovery()
    private val config = ProtocolCodec.decode(
        "ACK:DEVICE_CONFIG op=GET schema=1 platform_model=PLUS sensor_profile=J100_485 laser_installed=1 generation=3",
    ) as Event.ProfileConfigResult

    private fun capabilities(
        version: String = "1.0.0",
        build: String = "new-build-id",
        board: String = "sonicwave_esp32s3_n16r8",
        model: String = "PLUS",
        laser: String = "1",
    ) = ProtocolCodec.decode(
        "ACK:CAP fw=SW-ESP32-$version build=$build board=$board proto=2 platform_model=$model laser_installed=$laser",
    ) as Event.Capabilities

    private fun start(cap: Event.Capabilities = capabilities()) {
        discovery.begin(epoch, capWrite.sequence - 1)
        assertTrue(discovery.onCapabilities(epoch, cap, capWrite))
    }

    @Test fun legacyDependsOnTheActualReplyForBothModelsAndIndependentBuildNames() {
        for (version in listOf("1.0.0", "1.1.0", "1.1.1", "1.1.2")) {
            for (model in listOf(PlatformModel.BASE, PlatformModel.PLUS)) {
                start(capabilities(version, model = model.name, laser = if (model == PlatformModel.PLUS) "1" else "0"))
                assertEquals(model, discovery.onUnsupported(epoch, "INVALID_PARAM", getWrite))
            }
        }
    }

    @Test fun untaggedErrorRequiresAnUninterruptedCapThenGetOnThisDevice() {
        start()
        assertNull(discovery.onUnsupported(epoch + 1, "INVALID_PARAM", getWrite))
        assertNull(discovery.onUnsupported(epoch, "INVALID_PARAM", capWrite))
        assertNull(discovery.onUnsupported(epoch, "INVALID_PARAM", getWrite.copy(sequence = 11)))
        assertNull(discovery.onUnsupported(epoch, "BUSY", getWrite))
        assertNull(discovery.onUnsupported(epoch, "INVALID_PARAM", BleWriteStamp(10, "CAL:GET_MODEL")))
        assertEquals(PlatformModel.PLUS, discovery.onUnsupported(epoch, "INVALID_PARAM", getWrite))
        assertNull(discovery.onUnsupported(epoch, "INVALID_PARAM", getWrite))
    }

    @Test fun aForeignBoardOrInconsistentLaserFlagCannotUnlockLegacyWrites() {
        for (cap in listOf(capabilities(board = "other"), capabilities(laser = "0"), capabilities(model = "ULTRA"))) {
            start(cap)
            assertNull(discovery.onUnsupported(epoch, "INVALID_PARAM", getWrite))
        }
    }

    @Test fun malformedOrRejectedProfileConfigNeverFallsBackOnRetry() {
        start()
        discovery.onProfileEvidence(epoch)
        discovery.fail()
        start()
        assertNull(discovery.onUnsupported(epoch, "INVALID_PARAM", getWrite))
        discovery.retire()
        start()
        assertEquals(PlatformModel.PLUS, discovery.onUnsupported(epoch, "INVALID_PARAM", getWrite))
    }

    @Test fun profileFirmwareWithOldVersionUsesOneConfigAndCurrentIdentity() {
        for (version in listOf("1.0.0", "1.1.3", "1.1.4")) {
            start(capabilities(version, build = "ota-test-a"))
            assertTrue(discovery.isConfigReply(epoch, getWrite))
            discovery.onProfileEvidence(epoch)
            discovery.awaitIdentity(config)
            assertNull(discovery.onUnsupported(epoch, "INVALID_PARAM", getWrite))
            assertNull(discovery.onIdentity(epoch + 1, idWrite))
            assertNull(discovery.onIdentity(epoch, getWrite))
            assertEquals(config, discovery.onIdentity(epoch, idWrite))
            assertNull(discovery.onIdentity(epoch, idWrite))
        }
    }

    @Test fun aLateFirstCapStartsOnceWhileAnExpiredGetNeedsAFreshRead() {
        discovery.begin(epoch, 8)
        discovery.fail()
        assertFalse(discovery.onCapabilities(epoch, capabilities(), capWrite.copy(sequence = 8)))
        assertTrue(discovery.onCapabilities(epoch, capabilities(), capWrite))
        assertFalse(discovery.onCapabilities(epoch, capabilities(), capWrite))
        discovery.fail()
        assertNull(discovery.onUnsupported(epoch, "INVALID_PARAM", getWrite))
        discovery.begin(epoch, 10)
        assertFalse(discovery.onCapabilities(epoch, capabilities(), capWrite))
        assertTrue(discovery.onCapabilities(epoch, capabilities(), capWrite.copy(sequence = 11)))
        assertNull(discovery.onUnsupported(epoch, "INVALID_PARAM", getWrite))
        assertEquals(PlatformModel.PLUS, discovery.onUnsupported(epoch, "INVALID_PARAM", getWrite.copy(sequence = 12)))
    }
}
