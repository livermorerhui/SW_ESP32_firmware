package com.sonicwave.transport

data class BleWriteStamp(val sequence: Long, val line: String)

/** Receive-time connection identity; needed to reject events queued across reconnects. */
data class StampedBleLine(
    val epoch: Long,
    val line: String,
    val lastWrite: BleWriteStamp? = null,
)
