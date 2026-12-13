package com.sonicwave.protocol

sealed class Command {
    data object CapabilityQuery : Command()
    data object SnapshotQuery : Command()
    data object DeviceInfoQuery : Command()
    data object DeviceSecurityQuery : Command()
    data object DeviceModelQuery : Command()
    data class DeviceSetModel(val model: PlatformModel) : Command()
    data object DeviceResetModel : Command()
    data object DeviceIdentityQuery : Command()
    data object DeviceGetConfig : Command()
    /** Schema-1 configuration; the legacy laser_installed command remains separate. */
    data class DeviceSetProfileConfig(
        val platformModel: PlatformModel,
        val sensorProfile: SensorProfile,
    ) : Command()
    data class DeviceSetConfig(
        val platformModel: PlatformModel,
        val laserInstalled: Boolean,
    ) : Command()
    data class DegradedStartSet(val enabled: Boolean) : Command()
    data class WaveSet(val freqHz: Int, val intensity: Int) : Command()
    data object WaveStart : Command()
    data object WaveStop : Command()
    data object ScaleZero : Command()
    data object CalibrationZero : Command()
    data class ScaleCal(
        val zeroDistance: Float = -22.0f,
        val scaleFactor: Float = 1.0f,
    ) : Command()
    data class CalibrationCapture(val referenceWeightKg: Float) : Command()
    data object CalibrationGetModel : Command()
    /** Independent empty-distance owner; does not touch the weight model. */
    data object EmptyDistanceGet : Command()
    /** The ESP32 captures its own current fresh distance; no APP value is sent. */
    data object EmptyDistanceSetCurrent : Command()
    data class EmptyDistanceSet(val distanceMm: Float) : Command()
    data object EmptyDistanceClear : Command()
    /** Clears only the weight model a/b/c; the independent empty-distance anchor is preserved. */
    data object CalibrationClearWeightModel : Command()
    data class CalibrationSetModel(
        val type: CalibrationModelType,
        val referenceDistance: Float,
        val c0: Float,
        val c1: Float,
        val c2: Float,
    ) : Command()
    data class FallStopProtectionSet(val enabled: Boolean) : Command()
    data class LeaveProtectionSet(val enabled: Boolean) : Command()
    data class MotionSamplingModeSet(val enabled: Boolean) : Command()
    data class StreamSet(
        val enabled: Boolean,
        val rateHz: Int = 10,
    ) : Command()

    // Legacy commands for fallback mode.
    data object LegacyZero : Command()
    data class LegacySetPs(val zeroDistance: Float, val scaleFactor: Float) : Command()
    data class LegacyWaveFie(
        val freqHz: Int? = null,
        val intensity: Int? = null,
        val enable: Boolean? = null,
    ) : Command()
    data class LegacyRaw(val raw: String) : Command()
}

enum class DeviceState {
    IDLE,
    ARMED,
    RUNNING,
    FAULT_STOP,
    UNKNOWN,
}

enum class SafetyEffect {
    WARNING_ONLY,
    RECOVERABLE_PAUSE,
    ABNORMAL_STOP,
    UNKNOWN,
}

enum class WaveState {
    STOPPED,
    RUNNING,
    UNKNOWN,
}

enum class CalibrationModelType {
    LINEAR,
    QUADRATIC,
}

enum class PlatformModel {
    BASE,
    PLUS,
    PRO,
    ULTRA,
}

/** Stable schema-1 sensor identity, separate from transport backend names. */
enum class SensorProfile {
    NONE,
    J100_485,
    CYD3S1612_IIC,
}

enum class MeasurementCarrier {
    FORMAL_EVT_STREAM,
    LEGACY_CSV_FALLBACK,
}

enum class SensorRecordState { VALID, ABSENT, INVALID, READ_FAILED }

enum class StoredModel {
    BASE, PLUS, ABSENT, INVALID, READ_FAILED;

    val platformModel: PlatformModel?
        get() = when (this) {
            BASE -> PlatformModel.BASE
            PLUS -> PlatformModel.PLUS
            else -> null
        }
}

sealed class Event {
    data class DeviceInfo(
        val firmware: String?, val appSecurityVersion: Long?, val parameterNamespace: String?,
        val modelRepairSupported: Boolean,
    ) : Event()
    data class DeviceSecurity(val appSecurityVersion: Long) : Event()
    data class ModelRecords(
        val active: StoredModel, val legacy: StoredModel, val slot0: StoredModel, val slot1: StoredModel,
        val synchronized: Boolean, val laserState: SensorRecordState? = null,
    ) : Event() {
        fun confirms(model: PlatformModel): Boolean = synchronized && active.platformModel == model &&
            legacy == active && slot0 == active && slot1 == active
    }
    data class CalibrationModelReadError(val reason: String) : Event()
    data class ModelWriteAck(val operation: String, val model: PlatformModel) : Event()
    data class DeviceIdentity(
        val id: String,
        val version: Int,
        val raw: String,
    ) : Event()
    /** Only a fully validated schema-1 ACK may have success=true. */
    data class ProfileConfigResult(
        val operation: String,
        val success: Boolean,
        val schema: Int?,
        val platformModel: PlatformModel?,
        val sensorProfile: SensorProfile?,
        val laserInstalled: Boolean?,
        val generation: Long?,
        val reason: String?,
        val raw: String,
    ) : Event()
    /** Profile-aware D_e reply; legacy EMPTY results use EmptyDistanceResult. */
    data class ProfileEmptyDistanceResult(
        val operation: String,
        val success: Boolean,
        val status: String?,
        val distanceMm: Float?,
        val toleranceMm: Float?,
        val sensorProfile: SensorProfile?,
        val generation: Long?,
        val emptyRevision: Long?,
        val supported: Boolean?,
        val reason: String?,
        val raw: String,
    ) : Event()
    data class State(val state: DeviceState) : Event()
    data class Snapshot(
        val topState: DeviceState,
        val userPresent: Boolean?,
        val runtimeReady: Boolean?,
        val startReady: Boolean?,
        val baselineReady: Boolean?,
        val waveOutputActive: Boolean?,
        val currentReasonCode: String?,
        val currentSafetyEffect: String?,
        val stableWeightKg: Float?,
        val currentFrequencyHz: Float?,
        val currentIntensity: Int?,
        val platformModel: PlatformModel?,
        val laserInstalled: Boolean?,
        val laserAvailable: Boolean?,
        val protectionDegraded: Boolean?,
        val degradedStartAvailable: Boolean?,
        val degradedStartEnabled: Boolean?,
        val leaveStopEnabled: Boolean?,
        val raw: String,
    ) : Event()
    data class WaveOutput(
        val active: Boolean,
        val raw: String,
    ) : Event()
    data class Fault(val code: Int?, val reason: String) : Event()
    // 基线型主判断 verification contract。
    // 这里的字段应优先视为 firmware truth，而不是前端派生值。
    data class BaselineMain(
        val startReady: Boolean?,
        val baselineReady: Boolean,
        val stableWeightKg: Float?,
        val ma12WeightKg: Float?,
        val deviationKg: Float?,
        val ratio: Float?,
        val mainState: String,
        val abnormalDurationMs: Long?,
        val dangerDurationMs: Long?,
        val stopReason: String,
        val stopSource: String,
        val raw: String,
    ) : Event()
    data class Stop(
        val stopReason: String,
        val stopSource: String,
        val code: Int?,
        val effect: SafetyEffect,
        val state: DeviceState,
        val raw: String,
    ) : Event()
    data class Safety(
        val reason: String,
        val code: Int?,
        val effect: SafetyEffect,
        val state: DeviceState,
        val wave: WaveState,
        val extras: Map<String, String>,
        val raw: String,
    ) : Event()
    data class Nack(val reason: String) : Event()
    data class Error(val reason: String) : Event()
    data class Param(
        val zeroDistance: Float?,
        val scaleFactor: Float?,
        val extras: Map<String, String>,
    ) : Event()

    data class Stable(val stableWeightKg: Float?, val raw: String) : Event()
    data class StreamSample(
        val carrier: MeasurementCarrier,
        val sequence: Long?,
        val timestampMs: Long?,
        val distance: Float?,
        val weight: Float?,
        val ma12: Float?,
        val ma12Ready: Boolean,
        val valid: Boolean,
        val reason: String?,
        val raw: String,
        // The combined `valid` bit is retained for old firmware and old
        // clients.  New firmware reports the two measurement qualities
        // independently so a valid distance is still usable when the weight
        // model is unavailable.
        val distanceValid: Boolean = distance?.isFinite() == true,
        val weightValid: Boolean = weight?.isFinite() == true,
        val distanceReason: String? = null,
        val weightReason: String? = null,
        val sensorBackend: String? = null,
    ) : Event()
    data class CalibrationPoint(
        val index: Int?,
        val timestampMs: Long?,
        val distanceMm: Float?,
        val referenceWeightKg: Float?,
        val predictedWeightKg: Float?,
        val stableFlag: Boolean?,
        val validFlag: Boolean?,
        val raw: String,
    ) : Event()
    data class CalibrationModel(
        val type: CalibrationModelType?,
        val referenceDistance: Float?,
        val c0: Float?,
        val c1: Float?,
        val c2: Float?,
        val ready: Boolean? = null,
        val raw: String,
    ) : Event()
    data class CalibrationSetModelResult(
        val success: Boolean,
        val type: CalibrationModelType?,
        val ready: Boolean? = null,
        val reason: String?,
        val raw: String,
    ) : Event()
    data class CalibrationZeroResult(
        val success: Boolean,
        val reason: String?,
        val raw: String,
    ) : Event()
    data class EmptyDistanceResult(
        val operation: String?,
        val success: Boolean,
        val supported: Boolean,
        val status: String?,
        val distanceMm: Float?,
        val toleranceMm: Float?,
        val backend: String?,
        val reason: String?,
        val raw: String,
    ) : Event()
    data class WeightModelClearResult(
        val success: Boolean,
        val supported: Boolean,
        val ready: Boolean?,
        val reason: String?,
        val raw: String,
    ) : Event()
    data class DeviceConfig(
        val platformModel: PlatformModel?,
        val laserInstalled: Boolean?,
        val raw: String,
    ) : Event()
    data class FallStopProtection(
        val enabled: Boolean,
        val mode: String?,
        val raw: String,
    ) : Event()
    data class LeaveProtection(
        val enabled: Boolean,
        val supported: Boolean,
        val effect: String?,
        val raw: String,
    ) : Event()
    data class DegradedStart(
        val enabled: Boolean,
        val available: Boolean,
        val raw: String,
    ) : Event()
    data class StreamSubscription(
        val enabled: Boolean,
        val supported: Boolean,
        val rateHz: Int?,
        val raw: String,
    ) : Event()
    data class Capabilities(val values: Map<String, String>, val raw: String) : Event()
    data class LegacyInfo(val message: String) : Event()
    data class Ack(val raw: String) : Event()
}

enum class ProtocolMode {
    UNKNOWN,
    PRIMARY,
    LEGACY,
}

data class CapabilityResult(
    val mode: ProtocolMode,
    val capabilities: Event.Capabilities? = null,
    val reason: String? = null,
)
