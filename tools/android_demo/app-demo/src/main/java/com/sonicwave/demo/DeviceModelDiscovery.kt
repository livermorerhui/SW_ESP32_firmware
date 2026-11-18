package com.sonicwave.demo

import com.sonicwave.protocol.Event
import com.sonicwave.protocol.PlatformModel
import com.sonicwave.sdk.legacyPlatformModelOrNull
import com.sonicwave.transport.BleWriteStamp

/** Firmware uses an untagged INVALID_PARAM for an unknown GET_CONFIG. Only accept
 * that reply immediately after a CAP fence and a single read on this connection. */
internal class DeviceModelDiscovery {
    enum class Stage { INACTIVE, CAP, CONFIG, IDENTITY, COMPLETE, FAILED }

    var stage = Stage.INACTIVE
        private set
    var attempt = 0L
        private set
    private var epoch: Long? = null
    private var previousWrite = 0L
    private var capWrite = 0L
    private var legacyCandidate: PlatformModel? = null
    private var sawProfileProtocol = false
    private var pendingConfig: Event.ProfileConfigResult? = null

    fun begin(connectionEpoch: Long, latestSequence: Long) {
        if (connectionEpoch != epoch) sawProfileProtocol = false
        epoch = connectionEpoch
        attempt += 1
        previousWrite = latestSequence
        legacyCandidate = null
        pendingConfig = null
        stage = Stage.CAP
    }

    fun retire() {
        epoch = null
        stage = Stage.INACTIVE
        pendingConfig = null
    }

    fun onCapabilities(connectionEpoch: Long, cap: Event.Capabilities, write: BleWriteStamp?): Boolean {
        if (connectionEpoch != epoch || stage != Stage.CAP || write == null ||
            write.sequence <= previousWrite || write.line != "CAP?"
        ) return false
        capWrite = write.sequence
        legacyCandidate = if (cap.values["BOARD"] == "sonicwave_esp32s3_n16r8") cap.legacyPlatformModelOrNull() else null
        stage = Stage.CONFIG
        return true
    }

    fun isConfigReply(connectionEpoch: Long, write: BleWriteStamp?): Boolean =
        epoch == connectionEpoch && stage == Stage.CONFIG &&
            write != null && write.line == "DEVICE:GET_CONFIG" && write.sequence > capWrite

    fun onUnsupported(connectionEpoch: Long, reason: String, write: BleWriteStamp?): PlatformModel? {
        if (!isConfigReply(connectionEpoch, write) || write?.sequence != capWrite + 1 ||
            sawProfileProtocol || reason !in setOf("INVALID_PARAM", "UNKNOWN_CMD")
        ) return null
        val model = legacyCandidate ?: return null
        stage = Stage.COMPLETE
        return model
    }

    fun onProfileEvidence(connectionEpoch: Long) {
        if (epoch == connectionEpoch) sawProfileProtocol = true
    }

    fun awaitIdentity(config: Event.ProfileConfigResult) {
        pendingConfig = config
        stage = Stage.IDENTITY
    }

    fun onIdentity(connectionEpoch: Long, write: BleWriteStamp?): Event.ProfileConfigResult? {
        if (connectionEpoch != epoch || stage != Stage.IDENTITY || write == null ||
            write.line != "DEVICE:IDENTITY?" || write.sequence <= capWrite
        ) return null
        val config = pendingConfig ?: return null
        pendingConfig = null
        stage = Stage.COMPLETE
        return config
    }

    fun fail() {
        pendingConfig = null
        // A delayed first CAP can still start discovery after the CAP timeout.
        if (stage != Stage.CAP) stage = Stage.FAILED
    }
}
