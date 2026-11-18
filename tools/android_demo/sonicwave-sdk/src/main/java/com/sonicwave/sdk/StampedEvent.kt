package com.sonicwave.sdk

import com.sonicwave.protocol.Event
import com.sonicwave.transport.BleWriteStamp
import com.sonicwave.transport.StampedBleLine

/** The connection on which the firmware event was received. */
data class StampedEvent(
    val epoch: Long,
    val event: Event,
    val lastWrite: BleWriteStamp? = null,
)

internal fun StampedBleLine.isFromCurrentRequest(
    requestEpoch: Long,
    activeEpoch: Long?,
): Boolean = epoch > 0L && epoch == requestEpoch && activeEpoch == requestEpoch

/** Ignores notifications received before the requested command reached the GATT writer. */
internal fun StampedBleLine.followsWrite(expected: BleWriteStamp?): Boolean =
    expected != null && lastWrite == expected
