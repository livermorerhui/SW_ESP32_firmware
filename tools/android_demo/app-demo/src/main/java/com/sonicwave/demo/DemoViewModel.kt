package com.sonicwave.demo

import android.Manifest
import android.app.Application
import android.content.pm.PackageManager
import android.os.Build
import androidx.annotation.StringRes
import androidx.core.content.ContextCompat
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.sonicwave.protocol.CalibrationComparisonResult
import com.sonicwave.protocol.CalibrationModelType
import com.sonicwave.protocol.CapabilityResult
import com.sonicwave.protocol.Command
import com.sonicwave.protocol.DeviceState
import com.sonicwave.protocol.Event
import com.sonicwave.protocol.MeasurementCarrier
import com.sonicwave.protocol.PlatformModel
import com.sonicwave.protocol.ProtocolMode
import com.sonicwave.protocol.SafetyEffect
import com.sonicwave.protocol.SensorProfile
import com.sonicwave.protocol.WaveState
import com.sonicwave.sdk.ModelMaintenanceState
import com.sonicwave.sdk.DeviceReadStatus
import com.sonicwave.sdk.SonicWaveClient
import com.sonicwave.transport.BleWriteStamp
import com.sonicwave.transport.BleScanResult
import com.sonicwave.transport.ConnectionState
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.TimeoutCancellationException
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.joinAll
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlin.math.roundToInt

sealed interface ScanState {
    data object Idle : ScanState
    data object Scanning : ScanState
    data class Results(val count: Int) : ScanState
}

sealed interface PermissionState {
    data object Granted : PermissionState
    data class Missing(val missingPermissions: List<String>) : PermissionState
}

data class UiState(
    val scanState: ScanState = ScanState.Idle,
    val permissionState: PermissionState = PermissionState.Missing(emptyList()),
    val connectionState: ConnectionState = ConnectionState.Disconnected,
    val isConnected: Boolean = false,
    val connectedDeviceName: String? = null,
    val notifyEnabled: Boolean = false,
    val notifyError: String? = null,
    val capabilityInfo: String? = null,
    val protocolMode: ProtocolMode = ProtocolMode.UNKNOWN,
    val maintenance: ModelMaintenanceState = ModelMaintenanceState(),
    val modelSelectionMade: Boolean = false,
    val modelReadInProgress: Boolean = false,
    val modelWriteError: String? = null,
    val deviceIdentity: String? = null,
    val deviceSensorProfile: SensorProfile? = null,
    val deviceConfigGeneration: Long? = null,
    val deviceConfigVerified: Boolean = false,
    val legacyModelConfirmed: Boolean = false,
    val confirmedPlatformModel: PlatformModel? = null,
    val modelReadRetryAvailable: Boolean = false,
    /** A profile write cannot reuse the previous profile's start readiness. */
    val profileRuntimeRefreshPending: Boolean = false,
    /** Do not deploy a new model until the post-EMPTY model readback is resolved. */
    val emptyModelReadbackPending: Boolean = false,
    val emptyModelReadbackNeedsReconnect: Boolean = false,
    val profileHistoryReady: Boolean = false,
    val profileHistoryError: String? = null,
    val deviceEmptyRevision: Long? = null,
    val selectedSensorProfile: SensorProfile = SensorProfile.NONE,
    val profileDistanceReady: Boolean = false,
    val profileDistanceFault: Boolean = false,
    val streamSubscriptionConfirmed: Boolean = false,
    val devicePlatformModel: PlatformModel? = null,
    val deviceLaserInstalled: Boolean? = null,
    val deviceLaserAvailable: Boolean? = null,
    val deviceProtectionDegraded: Boolean? = null,
    val deviceDegradedStartAvailable: Boolean? = null,
    val deviceDegradedStartEnabled: Boolean? = null,
    val deviceRuntimeReady: Boolean? = null,
    val deviceStartReady: Boolean? = null,
    val deviceBaselineReady: Boolean? = null,
    val deviceReasonCode: String = "NONE",
    val deviceSafetyEffectCode: String = "NONE",
    val selectedPlatformModel: PlatformModel = PlatformModel.BASE,
    val selectedLaserInstalled: Boolean = false,
    val deviceConfigStatus: String? = null,
    val isDeviceConfigWritePending: Boolean = false,
    val deviceState: DeviceState = DeviceState.UNKNOWN,
    val faultStatus: FaultStatusUi = FaultStatusUi(),
    val safetyStatus: SafetyStatusUi = SafetyStatusUi(),
    val distance: Float? = null,
    val weight: Float? = null,
    val ma12: Float? = null,
    val measurementValid: Boolean = false,
    val distanceValid: Boolean = false,
    val weightValid: Boolean = false,
    val distanceInvalidReason: String? = null,
    val weightInvalidReason: String? = null,
    val sensorBackend: String? = null,
    val emptyDistance: EmptyDistanceState = EmptyDistanceState(),
    /** Null means the command has not been probed; false is a device truth. */
    val emptyDistanceControlSupported: Boolean? = null,
    val weightModel: WeightModelState = WeightModelState(),
    val weightModelClearSupported: Boolean? = null,
    val lastMeasurementSequence: Long? = null,
    val telemetryPoints: List<TelemetryPointUi> = emptyList(),
    val stableWeight: Float? = null,
    val stableWeightActive: Boolean = false,
    val calibrationZero: Float? = null,
    val calibrationFactor: Float? = null,
    val latestModel: CalibrationModelUi? = null,
    val latestCalibrationPoint: CalibrationPointUi? = null,
    val calibrationPoints: List<CalibrationPointUi> = emptyList(),
    val legacyUnattributedCalibrationPoints: List<CalibrationPointUi> = emptyList(),
    val legacyUnattributedSamplingSession: MotionSamplingSessionUi? = null,
    val comparisonResult: CalibrationComparisonResult? = null,
    val selectedComparisonModel: CalibrationModelType = CalibrationModelType.LINEAR,
    val modelOptions: List<CalibrationModelOptionUi> = SUPPORTED_CALIBRATION_MODEL_TYPES.map { type ->
        CalibrationModelOptionUi(
            type = type,
            selected = type == CalibrationModelType.LINEAR,
            available = false,
            prepared = false,
        )
    },
    val preparedModel: PreparedCalibrationModelUi? = null,
    val canDeployCalibrationModel: Boolean = false,
    val canCaptureCalibrationPoint: Boolean = false,
    val captureStatus: CaptureFeedbackUi? = null,
    val writeModelStatus: WriteModelFeedbackUi? = null,
    val lastAckOrError: String? = null,
    val streamWarning: String? = null,
    val rawLogLines: List<String> = emptyList(),
    val verboseStreamLogsEnabled: Boolean = false,
    val freq: Int = 20,
    val intensity: Int = 80,
    val freqInput: String = "20",
    val intensityInput: String = "80",
    val zeroInput: String = "-22.0",
    val factorInput: String = "1.0",
    val captureReferenceInput: String = "70.0",
    val modelType: CalibrationModelType = CalibrationModelType.LINEAR,
    val modelRefInput: String = "0.0",
    val modelC0Input: String = "0.0",
    val modelC1Input: String = "1.0",
    val modelC2Input: String = "0.0",
    val isEngineeringSectionExpanded: Boolean = false,
    val isRecording: Boolean = false,
    val recordingDestination: String? = null,
    val recordingStatus: String? = null,
    val waveRuntimeStartMs: Long? = null,
    val waveRuntimeElapsedMs: Long = 0L,
    val waveOutputActive: Boolean = false,
    val isWaveStartPending: Boolean = false,
    val isWaveStopPending: Boolean = false,
    val showLaserFaultDialog: Boolean = false,
    val testSession: TestSessionUi? = null,
    val testSessionNotice: String? = null,
    val isMotionSamplingActive: Boolean = false,
    val motionSamplingSession: MotionSamplingSessionUi? = null,
    val motionSamplingStatus: String? = null,
    val motionSamplingModeEnabled: Boolean = false,
    val fallStopEnabled: Boolean = true,
    val fallStopStateKnown: Boolean = false,
    val fallStopAckConfirmed: Boolean = false,
    val fallStopCapabilityVerified: Boolean = false,
    val isFallStopSyncInProgress: Boolean = false,
    val protectionWriteFeedback: String? = null,
    val leaveProtectionEnabled: Boolean = true,
    val leaveProtectionSupported: Boolean = false,
    val leaveProtectionStateKnown: Boolean = false,
    val leaveProtectionAckConfirmed: Boolean = false,
    val leaveProtectionCapabilityVerified: Boolean = false,
    val isLeaveProtectionSyncInProgress: Boolean = false,
    val isDeviceSheetVisible: Boolean = false,
    val scanResults: List<BleScanResult> = emptyList(),
    val statusLabel: String = "",
    val isConnecting: Boolean = false,
)

private data class PendingProfileSave(
    val owner: Pair<String, SensorProfile>,
    val snapshot: DemoSessionSnapshot,
    val serial: Long,
)

class DemoViewModel(application: Application) : AndroidViewModel(application) {
    private val client = SonicWaveClient(application)
    private val recorder = TelemetryRecorder(application)
    private val testSessionBridge = TestSessionBridge(nowProvider = { System.currentTimeMillis() })
    private val testSessionExporter = TestSessionExporter(application)
    private val motionSamplingExporter = MotionSamplingExporter(application)
    private val demoSessionPersistence = DemoSessionPersistence(application)
    private val recordingMutex = Mutex()
    private val measurementTrace = DemoMeasurementTrace()
    private val measurementDisplayStore = MeasurementDisplayStore(TELEMETRY_WINDOW_MS)
    private val rawConsoleStore = RawConsoleStore(MAX_RAW_LOG_LINES)
    private val calibrationSessionStore = CalibrationSessionStore()
    private val waveControlStateReducer = WaveControlStateReducer(
        timeProvider = { System.currentTimeMillis() },
    )
    private val motionSamplingStore = MotionSamplingSessionStore()
    private val profileConfigTransaction = ProfileConfigTransaction()
    private val profileEmptyTransaction = ProfileEmptyTransaction()
    private val wavePendingLifecycleStore = WavePendingLifecycleStore(
        nowProvider = { System.currentTimeMillis() },
    )

    private val _uiState = MutableStateFlow(UiState())
    val uiState: StateFlow<UiState> = _uiState.asStateFlow()
    private val _measurementDisplayState = MutableStateFlow(MeasurementDisplayUiState())
    val measurementDisplayState: StateFlow<MeasurementDisplayUiState> = _measurementDisplayState.asStateFlow()
    private val _rawConsoleState = MutableStateFlow(RawConsoleUiState())
    val rawConsoleState: StateFlow<RawConsoleUiState> = _rawConsoleState.asStateFlow()
    private val _testSessionPanelState = MutableStateFlow(TestSessionPanelUiState())
    val testSessionPanelState: StateFlow<TestSessionPanelUiState> = _testSessionPanelState.asStateFlow()

    private var selectedDeviceName: String? = null
    private var connectWorkflowJob: Job? = null
    private var connectRequestSerial: Long = 0L
    private var verifiedEmptyRead: Job? = null
    private var maintenanceJob: Job? = null
    private var maintenanceEpoch: Long? = null
    private val modelDiscovery = DeviceModelDiscovery()
    private var lastConnectionCapabilities: Event.Capabilities? = null
    private var profileRecoveryReadPending: Boolean = false
    private var profileConfigReadExpiredEpoch: Long? = null
    private var profileEmptyReadFailedEpoch: Long? = null
    private val profileStreamSubscriptionGate = ProfileStreamSubscriptionGate()
    private val profileSnapshotRefreshGate = ProfileSnapshotRefreshGate()
    private var profileHistoryFlushJob: Job? = null
    private val profileHistoryFlushJobs = mutableListOf<Job>()
    private var profileConfigTimeoutJob: Job? = null
    private var profileDistanceExpiryJob: Job? = null
    private var profileHistoryLoadJob: Job? = null
    private var profileObservedSequence: Long? = null
    private var profileDistanceLastAcceptedAtMs: Long = 0L
    private var consecutiveProfileSamples: Int = 0
    private var profileEpoch: Long? = null
    private var profileHistoryOwner: Pair<String, SensorProfile>? = null
    private var streamWatchdogJob: Job? = null
    private var waveTruthRefreshJob: Job? = null
    private var liveWaveParamSendJob: Job? = null
    private val waveLifecycleCommandGate = WaveLifecycleCommandGate()
    private var lastStreamAtMs: Long = 0L
    private var telemetrySessionStartMs: Long = 0L
    private var lastMeasurementDisplayPublishAtMs: Long = 0L
    private var lastRawConsolePublishAtMs: Long = 0L
    private var lastTestSessionPanelPublishAtMs: Long = 0L
    private var recordingSession: RecordingSession? = null
    private var lastRequestedWaveParams: Pair<Int, Int>? = null
    private var sessionCaptureSignals: SessionCaptureSignals = SessionCaptureSignals()
    private var disconnectRequested: Boolean = false
    private var hadConnectedSession: Boolean = false
    private var pendingCapture: PendingCalibrationCapture? = null
    private var awaitingCalibrationZeroResult: Boolean = false
    private var awaitingModelWriteResult: Boolean = false
    private var awaitingModelReadback: Boolean = false
    private var legacyModelWriteJob: Job? = null
    private var calibrationCaptureTimeoutJob: Job? = null
    private var calibrationZeroTimeoutJob: Job? = null
    private var modelWriteTimeoutJob: Job? = null
    private var modelReadbackTimeoutJob: Job? = null
    private var emptyDistanceTimeoutJob: Job? = null
    private var weightModelClearTimeoutJob: Job? = null
    private var weightModelClearSerial = 0L
    /** Confirmed D_e before the current SET/CLEAR transaction, if any. */
    private var pendingEmptyDistancePreviousConfirmedMm: Float? = null
    /** A CAL_MODEL frame from before EMPTY:GET must not revive the old model. */
    private var emptyModelRefreshEpoch: Long? = null
    private var emptyModelQuerySent: Boolean = false
    /** A successful EMPTY write revokes the old model even when D_e is unchanged. */
    private var emptyModelInvalidatedEpoch: Long? = null
    /** Distinguish an old GATT completion from a later EMPTY transaction on the same link. */
    private var emptyMutationSerial: Long = 0L
    private var emptyModelReadbackTimeoutJob: Job? = null
    private var persistenceWriteJob: Job? = null
    private var pendingPersistence: PendingProfileSave? = null
    private var pendingPersistenceChangedAtMs: Long = 0L
    private val inFlightProfileFlushes = mutableMapOf<Long, PendingProfileSave>()
    private var nextProfileFlushId: Long = 0L
    private var nextProfileSaveSerial: Long = 0L
    private val profileSaveLock = Any()
    private val lastSavedSerialByOwner = mutableMapOf<Pair<String, SensorProfile>, Long>()
    private var pendingWriteModelType: CalibrationModelType? = null
    private var pendingModelReadback: PreparedCalibrationModelUi? = null
    private var preferredLaserPlatformModel: PlatformModel = PlatformModel.PLUS
    private var lastAcceptanceSnapshotSignature: String? = null
    private var testSessionStore: TestSessionUi? = null
    private var motionSamplingSessionStore: MotionSamplingSessionUi? = null

    init {
        restorePersistedSessions()
        observeClient()
        refreshPermissionState()
        _uiState.update {
            calibrationSessionStore.withCaptureAvailability(
                it.copy(
                    safetyStatus = defaultSafetyStatus(),
                    statusLabel = currentStatusLabel(
                        connectionState = ConnectionState.Disconnected,
                        isScanning = false,
                    ),
                ),
            )
        }
    }

    private fun restorePersistedSessions() {
        viewModelScope.launch {
            val snapshot = withContext(Dispatchers.IO) {
                demoSessionPersistence.loadLegacyUnattributed()
            } ?: return@launch
            _uiState.update { state ->
                state.copy(
                    legacyUnattributedCalibrationPoints = snapshot.calibrationPoints,
                    legacyUnattributedSamplingSession = snapshot.samplingSession,
                )
            }
            appendSystemLog("[PERSISTENCE] legacy_read_only calibration_points=${snapshot.calibrationPoints.size} sampling_rows=${snapshot.samplingSession?.rows?.size ?: 0}")
        }
    }

    private fun sessionSnapshot(state: UiState): DemoSessionSnapshot = DemoSessionSnapshot(
        calibrationPoints = state.calibrationPoints,
        preparedModel = state.preparedModel,
        selectedModel = state.selectedComparisonModel,
        samplingSession = motionSamplingSessionStore,
        emptyDistance = state.emptyDistance,
        weightModel = state.weightModel,
    )

    private fun saveProfileSnapshot(pending: PendingProfileSave): Result<Unit> =
        synchronized(profileSaveLock) {
            if (pending.serial <= (lastSavedSerialByOwner[pending.owner] ?: -1L)) {
                Result.success(Unit)
            } else {
                runCatching {
                    demoSessionPersistence.saveForProfile(
                        pending.owner.first, pending.owner.second.name, pending.snapshot,
                    )
                    lastSavedSerialByOwner[pending.owner] = pending.serial
                }
            }
        }

    private fun persistSessions() {
        if (!_uiState.value.profileHistoryReady) return
        val owner = profileHistoryOwner ?: return
        val snapshot = sessionSnapshot(_uiState.value)
        pendingPersistence = PendingProfileSave(owner, snapshot, ++nextProfileSaveSerial)
        pendingPersistenceChangedAtMs = System.currentTimeMillis()
        if (persistenceWriteJob?.isActive == true) return
        persistenceWriteJob = viewModelScope.launch {
            val startedAt = System.currentTimeMillis()
            while (true) {
                delay(PERSISTENCE_DEBOUNCE_MS)
                val now = System.currentTimeMillis()
                if (now - pendingPersistenceChangedAtMs >= PERSISTENCE_DEBOUNCE_MS ||
                    now - startedAt >= PERSISTENCE_MAX_DELAY_MS) break
            }
            val pending = pendingPersistence ?: return@launch
            val result = withContext(Dispatchers.IO) {
                saveProfileSnapshot(pending)
            }
            if (result.isSuccess) {
                if (pendingPersistence === pending) pendingPersistence = null
            } else {
                val reason = result.exceptionOrNull()?.message ?: "UNKNOWN"
                appendSystemLog("[PERSISTENCE] save_failed reason=$reason")
                if (profileHistoryOwner == pending.owner) {
                    _uiState.update { it.copy(profileHistoryReady = false,
                        profileHistoryError = "本机历史保存失败；已停止继续录点和采样，请检查存储") }
                    stopMotionSamplingIfActive("历史保存失败，采样已停止")
                }
            }
            persistenceWriteJob = null
            if (result.isSuccess && pendingPersistence != null &&
                profileHistoryOwner == pendingPersistence?.owner && _uiState.value.profileHistoryReady
            ) persistSessions()
        }
    }

    private fun flushPendingProfileHistory(): Job? {
        persistenceWriteJob?.cancel()
        persistenceWriteJob = null
        val pending = pendingPersistence ?: return null
        pendingPersistence = null
        val flushId = ++nextProfileFlushId
        synchronized(inFlightProfileFlushes) { inFlightProfileFlushes[flushId] = pending }
        val job = viewModelScope.launch(Dispatchers.IO) {
            val result = saveProfileSnapshot(pending)
            if (result.isSuccess) {
                synchronized(inFlightProfileFlushes) { inFlightProfileFlushes.remove(flushId) }
            } else {
                appendSystemLog("[PERSISTENCE] flush_failed reason=${result.exceptionOrNull()?.message ?: "UNKNOWN"}")
            }
        }
        profileHistoryFlushJobs += job
        return job
    }

    private fun activateProfileHistory(deviceId: String, sensorProfile: SensorProfile, epoch: Long) {
        val owner = deviceId to sensorProfile
        if (profileHistoryOwner == owner && _uiState.value.profileHistoryReady) return
        flushPendingProfileHistory()?.let { profileHistoryFlushJob = it }
        val flushJobs = profileHistoryFlushJobs.toList()
        profileHistoryOwner = owner
        profileHistoryLoadJob?.cancel()
        motionSamplingSessionStore = null
        _uiState.update { state ->
            calibrationSessionStore.rebuildComparison(state.copy(
                profileHistoryReady = false,
                profileHistoryError = null,
                calibrationPoints = emptyList(),
                latestCalibrationPoint = null,
                selectedComparisonModel = CalibrationModelType.LINEAR,
                modelType = CalibrationModelType.LINEAR,
                preparedModel = null,
                motionSamplingSession = null,
                isMotionSamplingActive = false,
            ))
        }
        profileHistoryLoadJob = viewModelScope.launch {
            flushJobs.joinAll()
            val unsavedForOwner = synchronized(inFlightProfileFlushes) {
                inFlightProfileFlushes.filterValues { it.owner == owner }.toList()
            }.sortedBy { it.second.serial }
            val recovered = withContext(Dispatchers.IO) {
                unsavedForOwner.all { (flushId, pending) ->
                    val saved = saveProfileSnapshot(pending).isSuccess
                    if (saved) synchronized(inFlightProfileFlushes) {
                        inFlightProfileFlushes.remove(flushId)
                    }
                    saved
                }
            }
            if (!recovered) {
                if (profileHistoryOwner == owner && client.currentConnectionEpoch == epoch) {
                    _uiState.update { it.copy(
                        profileHistoryReady = false,
                        profileHistoryError = "本机历史尚未保存成功；已保留未保存数据，请检查存储后重新连接",
                    ) }
                }
                return@launch
            }
            val result = withContext(Dispatchers.IO) {
                demoSessionPersistence.loadForProfileResult(deviceId, sensorProfile.name)
            }
            if (profileHistoryOwner != owner || client.currentConnectionEpoch != epoch ||
                _uiState.value.deviceIdentity != deviceId || _uiState.value.deviceSensorProfile != sensorProfile
            ) return@launch
            if (result == ProfileSessionLoadResult.Corrupt) {
                _uiState.update { it.copy(profileHistoryReady = false,
                    profileHistoryError = "本机这台设备的历史文件无法读取；已停止录点和采样，原文件未覆盖") }
                appendSystemLog("[PERSISTENCE] profile_history_corrupt id=$deviceId profile=${sensorProfile.name}")
                return@launch
            }
            val snapshot = (result as? ProfileSessionLoadResult.Loaded)?.snapshot
            motionSamplingSessionStore = snapshot?.samplingSession
            _uiState.update { state ->
                calibrationSessionStore.rebuildComparison(state.copy(
                    calibrationPoints = snapshot?.calibrationPoints.orEmpty(),
                    selectedComparisonModel = snapshot?.selectedModel ?: CalibrationModelType.LINEAR,
                    modelType = snapshot?.selectedModel ?: CalibrationModelType.LINEAR,
                    preparedModel = snapshot?.preparedModel,
                    motionSamplingSession = snapshot?.samplingSession,
                    isMotionSamplingActive = false,
                    profileHistoryReady = true,
                    profileHistoryError = null,
                ))
            }
            appendSystemLog("[PERSISTENCE] profile_restored id=$deviceId profile=${sensorProfile.name} points=${snapshot?.calibrationPoints?.size ?: 0} rows=${snapshot?.samplingSession?.rows?.size ?: 0}")
            persistSessions()
        }
    }

    fun refreshPermissionState() {
        val missing = requiredAppPermissions().filterNot(::hasPermission)
        _uiState.update { current ->
            current.copy(
                permissionState = if (missing.isEmpty()) {
                    PermissionState.Granted
                } else {
                    PermissionState.Missing(missing)
                },
            )
        }
    }

    fun openScanSheetAndStartScan() {
        refreshPermissionState()
        val hasPermission = _uiState.value.permissionState is PermissionState.Granted
        if (!hasPermission) {
            _uiState.update {
                calibrationSessionStore.withCaptureAvailability(
                    it.copy(
                        isDeviceSheetVisible = false,
                        scanState = ScanState.Idle,
                        statusLabel = currentStatusLabel(connectionState = it.connectionState, isScanning = false),
                    ),
                )
            }
            return
        }

        client.startScan(preferredNamePrefixes = listOf("SonicWave", "Sonicwave", "Vibrate"))
        _uiState.update {
            calibrationSessionStore.withCaptureAvailability(
                it.copy(
                    isDeviceSheetVisible = true,
                    scanState = ScanState.Scanning,
                    statusLabel = currentStatusLabel(connectionState = it.connectionState, isScanning = true),
                ),
            )
        }
    }

    fun closeScanSheet() {
        client.stopScan()
        _uiState.update {
            calibrationSessionStore.withCaptureAvailability(
                it.copy(
                    isDeviceSheetVisible = false,
                    scanState = ScanState.Idle,
                    statusLabel = currentStatusLabel(connectionState = it.connectionState, isScanning = false),
                ),
            )
        }
    }

    fun connectToDevice(device: BleScanResult) {
        connectToDeviceInternal(device)
    }

    private fun connectToDeviceInternal(device: BleScanResult) {
        stopMotionSamplingIfActive(text(R.string.motion_sampling_status_stopped_disconnect))
        connectWorkflowJob?.cancel()
        val requestSerial = ++connectRequestSerial
        flushPendingProfileHistory()?.let { profileHistoryFlushJob = it }
        profileHistoryOwner = null
        profileHistoryLoadJob?.cancel()
        profileConfigTransaction.clear()
        profileEmptyTransaction.clear()
        profileConfigTimeoutJob?.cancel()
        profileDistanceExpiryJob?.cancel()
        profileObservedSequence = null
        profileDistanceLastAcceptedAtMs = 0L
        consecutiveProfileSamples = 0
        profileEpoch = null
        lastConnectionCapabilities = null
        verifiedEmptyRead?.cancel()
        maintenanceJob?.cancel()
        maintenanceEpoch = null
        modelDiscovery.retire()
        profileRecoveryReadPending = false
        profileConfigReadExpiredEpoch = null
        profileEmptyReadFailedEpoch = null
        profileStreamSubscriptionGate.retire()
        profileSnapshotRefreshGate.retire()
        selectedDeviceName = device.name ?: device.address
        lastAcceptanceSnapshotSignature = null
        disconnectRequested = false
        hadConnectedSession = false
        pendingCapture = null
        calibrationCaptureTimeoutJob?.cancel()
        calibrationCaptureTimeoutJob = null
        awaitingCalibrationZeroResult = false
        calibrationZeroTimeoutJob?.cancel()
        calibrationZeroTimeoutJob = null
        awaitingModelWriteResult = false
        modelWriteTimeoutJob?.cancel()
        modelWriteTimeoutJob = null
        awaitingModelReadback = false
        modelReadbackTimeoutJob?.cancel()
        modelReadbackTimeoutJob = null
        emptyDistanceTimeoutJob?.cancel()
        emptyDistanceTimeoutJob = null
        pendingEmptyDistancePreviousConfirmedMm = null
        emptyModelRefreshEpoch = null
        emptyModelQuerySent = false
        emptyModelInvalidatedEpoch = null
        emptyModelReadbackTimeoutJob?.cancel()
        emptyModelReadbackTimeoutJob = null
        weightModelClearTimeoutJob?.cancel()
        weightModelClearTimeoutJob = null
        legacyModelWriteJob?.cancel()
        pendingWriteModelType = null
        pendingModelReadback = null
        wavePendingLifecycleStore.clearAll()
        preferredLaserPlatformModel = PlatformModel.PLUS
        sessionCaptureSignals = SessionCaptureSignals()
        client.stopScan()
        streamWatchdogJob?.cancel()
        waveTruthRefreshJob?.cancel()
        telemetrySessionStartMs = 0L
        lastStreamAtMs = 0L
        measurementTrace.reset()
        resetMeasurementDisplayState()
        resetRawConsoleState()
        resetSessionStores(clearTestSession = false, clearMotionSamplingSession = true)
        motionSamplingSessionStore = null

        _uiState.update {
            calibrationSessionStore.withCaptureAvailability(
                    it.copy(
                        scanState = ScanState.Idle,
                        statusLabel = currentStatusLabel(connectionState = ConnectionState.Connecting, isScanning = false),
                        isConnecting = true,
                        connectedDeviceName = selectedDeviceName,
                        capabilityInfo = null,
                        protocolMode = ProtocolMode.UNKNOWN,
                        maintenance = ModelMaintenanceState(),
                        modelReadInProgress = false,
                        modelWriteError = null,
                        modelSelectionMade = false,
                        deviceIdentity = null,
                        deviceSensorProfile = null,
                        deviceConfigGeneration = null,
                        deviceConfigVerified = false,
                        legacyModelConfirmed = false,
                        confirmedPlatformModel = null,
                        modelReadRetryAvailable = false,
                        profileRuntimeRefreshPending = false,
                        emptyModelReadbackPending = false,
                        emptyModelReadbackNeedsReconnect = false,
                        profileHistoryReady = false,
                        deviceEmptyRevision = null,
                        selectedSensorProfile = SensorProfile.NONE,
                        profileDistanceReady = false,
                        profileDistanceFault = false,
                        streamSubscriptionConfirmed = false,
                        devicePlatformModel = null,
                        deviceLaserInstalled = null,
                        deviceLaserAvailable = null,
                        deviceProtectionDegraded = null,
                        deviceDegradedStartAvailable = null,
                        deviceDegradedStartEnabled = null,
                        deviceRuntimeReady = null,
                        deviceStartReady = null,
                        deviceBaselineReady = null,
                        deviceReasonCode = "NONE",
                        deviceSafetyEffectCode = "NONE",
                        selectedPlatformModel = PlatformModel.BASE,
                        selectedLaserInstalled = false,
                        deviceConfigStatus = null,
                        isDeviceConfigWritePending = false,
                        notifyEnabled = false,
                        notifyError = null,
                        streamWarning = null,
                        measurementValid = false,
                        emptyDistance = EmptyDistanceState(),
                        calibrationPoints = emptyList(),
                        latestCalibrationPoint = null,
                        preparedModel = null,
                        comparisonResult = null,
                        motionSamplingSession = null,
                        emptyDistanceControlSupported = null,
                        weightModel = WeightModelState(),
                        weightModelClearSupported = null,
                        lastMeasurementSequence = null,
                        ma12 = null,
                        telemetryPoints = emptyList(),
                        isRecording = false,
                        recordingDestination = null,
                        recordingStatus = null,
                        waveOutputActive = false,
                        isWaveStartPending = false,
                        isWaveStopPending = false,
                        showLaserFaultDialog = false,
                        protectionWriteFeedback = null,
                        fallStopEnabled = true,
                        fallStopStateKnown = false,
                        fallStopAckConfirmed = false,
                        fallStopCapabilityVerified = false,
                        isFallStopSyncInProgress = false,
                        leaveProtectionEnabled = true,
                        leaveProtectionSupported = false,
                        leaveProtectionStateKnown = false,
                        leaveProtectionAckConfirmed = false,
                        leaveProtectionCapabilityVerified = false,
                        isLeaveProtectionSyncInProgress = false,
                        testSession = null,
                        testSessionNotice = null,
                        captureStatus = null,
                        writeModelStatus = null,
                        stableWeight = null,
                        stableWeightActive = false,
                        deviceState = DeviceState.UNKNOWN,
                        faultStatus = FaultStatusUi(),
                        safetyStatus = defaultSafetyStatus(),
                    ),
                ).resetWaveRuntime()
        }
        publishTestSessionPanel(force = true)

        connectWorkflowJob = viewModelScope.launch {
            runCatching {
                client.connect(device.id)
            }.onSuccess {
                if (requestSerial != connectRequestSerial) return@onSuccess
                val connectedEpoch = client.currentConnectionEpoch ?: return@onSuccess
                modelDiscovery.begin(connectedEpoch, client.latestWriteSequence)
                scheduleProfileConfigReadTimeout(connectedEpoch)
                DemoAcceptanceDiagnostics.event(
                    "CONNECT_SUCCESS",
                    "epoch" to connectedEpoch,
                    "device" to device.id,
                )
                _uiState.update {
                    calibrationSessionStore.withCaptureAvailability(
                        it.copy(
                            notifyEnabled = true,
                            notifyError = null,
                        ),
                    )
                }
                appendSystemLog(text(R.string.log_notify_enabled))

                val connectAtMs = System.currentTimeMillis()
                telemetrySessionStartMs = connectAtMs
                startStreamWatchdog(connectAtMs)

                val probe = probeCapabilitiesWithRetry(source = "connect", expectedEpoch = connectedEpoch)
                if (requestSerial != connectRequestSerial ||
                    client.currentConnectionEpoch != connectedEpoch
                ) return@onSuccess

                _uiState.update {
                    calibrationSessionStore.withCaptureAvailability(
                        it.copy(
                            isDeviceSheetVisible = false,
                            capabilityInfo = it.capabilityInfo ?: probe?.let(::formatCapabilityInfo),
                            protocolMode = mergeProtocolMode(
                                currentMode = it.protocolMode,
                                observedMode = probe?.mode,
                            ),
                            lastAckOrError = probe?.reason ?: text(R.string.message_connected),
                        ),
                    )
                }
                probe?.reason?.let { reason ->
                    appendSystemLog(text(R.string.log_capability_probe_result, reason))
                }
                // The stamped CAP event, including one received after this timeout,
                // starts discovery. All other startup reads wait for that decision.
                if (probe?.capabilities == null && modelDiscovery.stage == DeviceModelDiscovery.Stage.CAP) {
                    failModelRead("未读到设备信息，请重新读取")
                }
            }.onFailure { error ->
                if (error is CancellationException || requestSerial != connectRequestSerial) return@onFailure
                _uiState.update {
                    calibrationSessionStore.withCaptureAvailability(
                        it.copy(
                            lastAckOrError = text(
                                R.string.message_connect_failed,
                                error.message ?: text(R.string.common_not_available),
                            ),
                            isConnecting = false,
                            notifyEnabled = false,
                            notifyError = error.message,
                            statusLabel = currentStatusLabel(
                                connectionState = it.connectionState,
                                isScanning = false,
                            ),
                        ),
                    )
                }
            }
        }
    }

    fun disconnect() = disconnectInternal()

    private fun disconnectInternal() {
        stopMotionSamplingIfActive(text(R.string.motion_sampling_status_stopped_disconnect))
        connectWorkflowJob?.cancel()
        connectWorkflowJob = null
        connectRequestSerial++
        flushPendingProfileHistory()?.let { profileHistoryFlushJob = it }
        profileHistoryOwner = null
        profileHistoryLoadJob?.cancel()
        profileConfigTransaction.clear()
        profileEmptyTransaction.clear()
        profileConfigTimeoutJob?.cancel()
        profileDistanceExpiryJob?.cancel()
        profileObservedSequence = null
        profileDistanceLastAcceptedAtMs = 0L
        consecutiveProfileSamples = 0
        profileEpoch = null
        lastConnectionCapabilities = null
        verifiedEmptyRead?.cancel()
        maintenanceJob?.cancel()
        maintenanceEpoch = null
        modelDiscovery.retire()
        profileRecoveryReadPending = false
        profileConfigReadExpiredEpoch = null
        profileEmptyReadFailedEpoch = null
        profileStreamSubscriptionGate.retire()
        profileSnapshotRefreshGate.retire()
        disconnectRequested = true
        hadConnectedSession = false
        pendingCapture = null
        calibrationCaptureTimeoutJob?.cancel()
        calibrationCaptureTimeoutJob = null
        awaitingCalibrationZeroResult = false
        calibrationZeroTimeoutJob?.cancel()
        calibrationZeroTimeoutJob = null
        awaitingModelWriteResult = false
        modelWriteTimeoutJob?.cancel()
        modelWriteTimeoutJob = null
        awaitingModelReadback = false
        modelReadbackTimeoutJob?.cancel()
        modelReadbackTimeoutJob = null
        emptyDistanceTimeoutJob?.cancel()
        emptyDistanceTimeoutJob = null
        pendingEmptyDistancePreviousConfirmedMm = null
        emptyModelRefreshEpoch = null
        emptyModelQuerySent = false
        emptyModelInvalidatedEpoch = null
        emptyModelReadbackTimeoutJob?.cancel()
        emptyModelReadbackTimeoutJob = null
        weightModelClearTimeoutJob?.cancel()
        weightModelClearTimeoutJob = null
        legacyModelWriteJob?.cancel()
        pendingWriteModelType = null
        pendingModelReadback = null
        wavePendingLifecycleStore.clearAll()
        finishTestSessionIfRecording(
            result = "ABNORMAL_STOP",
            stopReason = "BLE_DISCONNECTED",
            stopSource = "FORMAL_SAFETY_OTHER",
        )
        sessionCaptureSignals = SessionCaptureSignals()
        client.disconnect()
        selectedDeviceName = null
        streamWatchdogJob?.cancel()
        waveTruthRefreshJob?.cancel()
        stopRecordingIfActive(text(R.string.recording_stopped_disconnect))
        stopMotionSamplingIfActive(text(R.string.motion_sampling_status_stopped_disconnect))
        telemetrySessionStartMs = 0L
        resetMeasurementDisplayState()
        resetSessionStores(clearTestSession = false, clearMotionSamplingSession = true)
        motionSamplingSessionStore = null
        _uiState.update {
            calibrationSessionStore.withCaptureAvailability(
                    it.copy(
                        connectedDeviceName = null,
                        isConnecting = false,
                        notifyEnabled = false,
                        notifyError = null,
                        capabilityInfo = null,
                        protocolMode = ProtocolMode.UNKNOWN,
                        maintenance = ModelMaintenanceState(),
                        modelReadInProgress = false,
                        modelWriteError = null,
                        modelSelectionMade = false,
                        deviceIdentity = null,
                        deviceSensorProfile = null,
                        deviceConfigGeneration = null,
                        deviceConfigVerified = false,
                        legacyModelConfirmed = false,
                        confirmedPlatformModel = null,
                        modelReadRetryAvailable = false,
                        profileRuntimeRefreshPending = false,
                        emptyModelReadbackPending = false,
                        emptyModelReadbackNeedsReconnect = false,
                        profileHistoryReady = false,
                        deviceEmptyRevision = null,
                        selectedSensorProfile = SensorProfile.NONE,
                        profileDistanceReady = false,
                        profileDistanceFault = false,
                        streamSubscriptionConfirmed = false,
                        devicePlatformModel = null,
                        deviceLaserInstalled = null,
                        deviceLaserAvailable = null,
                        deviceProtectionDegraded = null,
                        deviceDegradedStartAvailable = null,
                        deviceDegradedStartEnabled = null,
                        deviceRuntimeReady = null,
                        deviceStartReady = null,
                        deviceBaselineReady = null,
                        deviceReasonCode = "NONE",
                        deviceSafetyEffectCode = "NONE",
                        selectedPlatformModel = PlatformModel.BASE,
                        selectedLaserInstalled = false,
                        deviceConfigStatus = null,
                        isDeviceConfigWritePending = false,
                        streamWarning = null,
                        isRecording = false,
                        recordingDestination = null,
                        recordingStatus = text(R.string.recording_stopped_disconnect),
                        waveOutputActive = false,
                        isWaveStartPending = false,
                        isWaveStopPending = false,
                        showLaserFaultDialog = false,
                        protectionWriteFeedback = null,
                        fallStopEnabled = true,
                        fallStopStateKnown = false,
                        fallStopAckConfirmed = false,
                        fallStopCapabilityVerified = false,
                        isFallStopSyncInProgress = false,
                        leaveProtectionEnabled = true,
                        leaveProtectionSupported = false,
                        leaveProtectionStateKnown = false,
                        leaveProtectionAckConfirmed = false,
                        leaveProtectionCapabilityVerified = false,
                        isLeaveProtectionSyncInProgress = false,
                        testSessionNotice = text(R.string.test_session_notice_stopped_disconnect),
                        captureStatus = null,
                        writeModelStatus = null,
                        motionSamplingModeEnabled = false,
                        stableWeight = null,
                        stableWeightActive = false,
                        emptyDistance = EmptyDistanceState(),
                        calibrationPoints = emptyList(),
                        latestCalibrationPoint = null,
                        preparedModel = null,
                        comparisonResult = null,
                        motionSamplingSession = null,
                        emptyDistanceControlSupported = null,
                        weightModel = WeightModelState(),
                        weightModelClearSupported = null,
                        measurementValid = false,
                        lastMeasurementSequence = null,
                        ma12 = null,
                        safetyStatus = defaultSafetyStatus(),
                        statusLabel = currentStatusLabel(
                            connectionState = ConnectionState.Disconnected,
                            isScanning = isScanActive(it.scanState),
                        ),
                    ),
                ).resetWaveRuntime()
        }
        publishTestSessionPanel(force = true)
    }

    fun updateZeroInput(value: String) {
        _uiState.update { it.copy(zeroInput = value) }
    }

    fun updateFactorInput(value: String) {
        _uiState.update { it.copy(factorInput = value) }
    }

    fun updateCaptureReferenceInput(value: String) {
        _uiState.update { it.copy(captureReferenceInput = value) }
    }

    fun updateSelectedPlatformModel(model: PlatformModel) {
        if (!_uiState.value.canSelectPlatformModel()) return
        if (model != PlatformModel.BASE) {
            preferredLaserPlatformModel = model
        }
        DemoAcceptanceDiagnostics.event(
            "MODEL_SELECTION_CHANGED",
            "selected_model" to model.name,
            "device_model" to _uiState.value.devicePlatformModel?.name,
            "config_verified" to _uiState.value.deviceConfigVerified,
        )
        _uiState.update { state ->
            state.copy(
                selectedPlatformModel = model,
                modelSelectionMade = true,
                modelWriteError = null,
                selectedLaserInstalled = model != PlatformModel.BASE,
                selectedSensorProfile = if (model == PlatformModel.BASE) SensorProfile.NONE
                    else state.deviceSensorProfile ?: SensorProfile.NONE,
            )
        }
    }

    fun updateSelectedSensorProfile(profile: SensorProfile) {
        _uiState.update { state ->
            if (state.selectedPlatformModel != PlatformModel.PLUS) state
            else state.copy(selectedSensorProfile = profile)
        }
    }

    fun updateSelectedLaserInstalled(installed: Boolean) {
        _uiState.update { state ->
            val nextModel = when {
                !installed -> PlatformModel.BASE
                state.selectedPlatformModel != PlatformModel.BASE -> state.selectedPlatformModel
                else -> preferredLaserPlatformModel
            }
            if (nextModel != PlatformModel.BASE) {
                preferredLaserPlatformModel = nextModel
            }
            state.copy(
                selectedPlatformModel = nextModel,
                selectedLaserInstalled = installed,
            )
        }
    }

    fun updateModelReferenceInput(value: String) {
        _uiState.update { state ->
            calibrationSessionStore.updateManualModelInput(state, referenceInput = value)
        }
        persistSessions()
    }

    fun updateModelC0Input(value: String) {
        _uiState.update { state ->
            calibrationSessionStore.updateManualModelInput(state, c0Input = value)
        }
        persistSessions()
    }

    fun updateModelC1Input(value: String) {
        _uiState.update { state ->
            calibrationSessionStore.updateManualModelInput(state, c1Input = value)
        }
        persistSessions()
    }

    fun updateModelC2Input(value: String) {
        _uiState.update { state ->
            calibrationSessionStore.updateManualModelInput(state, c2Input = value)
        }
        persistSessions()
    }

    fun toggleEngineeringSection() {
        _uiState.update { it.copy(isEngineeringSectionExpanded = !it.isEngineeringSectionExpanded) }
    }

    fun toggleVerboseStreamLogs() {
        _uiState.update { state ->
            state.copy(verboseStreamLogsEnabled = !state.verboseStreamLogsEnabled)
        }
        publishRawConsole(force = true)
        appendSystemLog("[LOG] streamVerbose enabled=${_uiState.value.verboseStreamLogsEnabled}")
    }

    fun updateModelType(type: CalibrationModelType) {
        _uiState.update { state ->
            calibrationSessionStore.selectModelType(state, type)
        }
        persistSessions()
        val prepared = _uiState.value.preparedModel
        if (prepared != null && prepared.type == type) {
            appendSystemLog(
                "[CAL_UI] selectedModel=${type.name} preparedRef=${prepared.referenceDistance} c0=${prepared.c0} c1=${prepared.c1} c2=${prepared.c2}",
            )
        } else {
            appendSystemLog("[CAL_UI] selectedModel=${type.name} preparedModel=UNAVAILABLE")
        }
    }

    fun updateFreqInput(value: String) {
        val sanitized = sanitizeWaveInput(value)
        _uiState.update { state ->
            state.copy(
                freqInput = sanitized,
                freq = sanitized.toIntOrNull() ?: state.freq,
            )
        }
        scheduleLiveWaveParamSend(trigger = "freq_input")
    }

    fun updateIntensityInput(value: String) {
        val sanitized = sanitizeAndClampWaveInput(
            value = value,
            min = WAVE_INTENSITY_MIN,
            max = WAVE_INTENSITY_MAX,
        )
        _uiState.update { state ->
            state.copy(
                intensityInput = sanitized,
                intensity = sanitized.toIntOrNull() ?: state.intensity,
            )
        }
        scheduleLiveWaveParamSend(trigger = "intensity_input")
    }

    fun commitFreqInput() {
        _uiState.update { state ->
            if (shouldAutoSendLiveWaveParams(state)) {
                val normalized = normalizeWaveInput(
                    input = state.freqInput,
                    fallback = state.freq,
                    min = WAVE_FREQUENCY_MIN,
                    max = WAVE_FREQUENCY_MAX,
                )
                state.copy(freqInput = normalized.toString(), freq = normalized)
            } else {
                // Keep frequency editing permissive while idle so values like
                // "1" can become "15"; hard clamping is deferred until send.
                state.copy(freqInput = sanitizeWaveInput(state.freqInput))
            }
        }
        scheduleLiveWaveParamSend(trigger = "freq_commit", immediate = true)
    }

    fun commitIntensityInput() {
        _uiState.update { state ->
            val normalized = normalizeWaveInput(
                input = state.intensityInput,
                fallback = state.intensity,
                min = WAVE_INTENSITY_MIN,
                max = WAVE_INTENSITY_MAX,
            )
            state.copy(intensityInput = normalized.toString(), intensity = normalized)
        }
        scheduleLiveWaveParamSend(trigger = "intensity_commit", immediate = true)
    }

    fun setPresetFrequency(freq: Int) {
        _uiState.update { it.copy(freqInput = freq.toString(), freq = freq) }
        appendSystemLog("[WAVE_UI] preset frequency=$freq")
        scheduleLiveWaveParamSend(trigger = "freq_preset", immediate = true)
    }

    fun setPresetIntensity(intensity: Int) {
        _uiState.update { it.copy(intensityInput = intensity.toString(), intensity = intensity) }
        appendSystemLog("[WAVE_UI] preset intensity=$intensity")
        scheduleLiveWaveParamSend(trigger = "intensity_preset", immediate = true)
    }

    fun sendZero() {
        sendCommand(Command.ScaleZero, "SCALE:ZERO")
    }

    fun sendCalibrate() {
        val zero = _uiState.value.zeroInput.toFloatOrNull()
        val factor = _uiState.value.factorInput.toFloatOrNull()
        if (zero == null || factor == null) {
            _uiState.update { it.copy(lastAckOrError = text(R.string.message_invalid_calibration)) }
            return
        }
        sendCommand(Command.ScaleCal(zeroDistance = zero, scaleFactor = factor), "SCALE:CAL")
    }

    fun sendWaveStart() {
        val state = _uiState.value
        // Frequency stays editable during typing; Start normalizes it into the
        // actual device send range and updates the field to the sent value.
        val freq = normalizeWaveInput(
            input = state.freqInput,
            fallback = state.freq,
            min = WAVE_FREQUENCY_MIN,
            max = WAVE_FREQUENCY_MAX,
        )
        val intensity = normalizeWaveInput(
            input = state.intensityInput,
            fallback = state.intensity,
            min = WAVE_INTENSITY_MIN,
            max = WAVE_INTENSITY_MAX,
        )

        _uiState.update {
            it.copy(
                freq = freq,
                intensity = intensity,
                freqInput = freq.toString(),
                intensityInput = intensity.toString(),
            )
        }

        val normalizedState = _uiState.value
        if (normalizedState.isDeviceConfigWritePending || normalizedState.profileRuntimeRefreshPending) {
            _uiState.update { it.copy(lastAckOrError = startBlockedMessage(normalizedState)) }
            return
        }
        if (!normalizedState.canStartWave()) {
            _uiState.update {
                it.copy(lastAckOrError = startBlockedMessage(normalizedState))
            }
            return
        }

        wavePendingLifecycleStore.clearAll()
        val startCommandToken = waveLifecycleCommandGate.beginStart()
        wavePendingLifecycleStore.beginStart(
            freq = freq,
            intensity = intensity,
        )
        lastRequestedWaveParams = null
        _uiState.update { it.syncWaveControlFlags() }

        viewModelScope.launch {
            runCatching {
                client.send(Command.WaveSet(freqHz = freq, intensity = intensity))
                if (!waveLifecycleCommandGate.canContinueStart(
                        token = startCommandToken,
                        hasPendingStart = wavePendingLifecycleStore.hasPendingStart,
                        hasPendingStop = wavePendingLifecycleStore.hasPendingStop,
                    )
                ) {
                    appendSystemLog("[WAVE_UI] stale start command suppressed after WAVE:SET")
                    return@runCatching
                }
                client.send(Command.WaveStart)
            }.onSuccess {
                if (waveLifecycleCommandGate.canContinueStart(
                        token = startCommandToken,
                        hasPendingStart = wavePendingLifecycleStore.hasPendingStart,
                        hasPendingStop = wavePendingLifecycleStore.hasPendingStop,
                    )
                ) {
                    lastRequestedWaveParams = freq to intensity
                    schedulePendingWaveTruthRefresh("WAVE_START_SENT")
                    _uiState.update {
                        it.copy(
                            lastAckOrError = text(R.string.message_sent_wave_start_bundle),
                        )
                    }
                }
            }.onFailure { error ->
                if (!waveLifecycleCommandGate.canContinueStart(
                        token = startCommandToken,
                        hasPendingStart = wavePendingLifecycleStore.hasPendingStart,
                        hasPendingStop = wavePendingLifecycleStore.hasPendingStop,
                    )
                ) {
                    appendSystemLog("[WAVE_UI] stale start failure ignored reason=${error.message ?: "UNKNOWN"}")
                    return@onFailure
                }
                wavePendingLifecycleStore.clearStart()
                cancelPendingWaveStop("START_SEND_FAILURE")
                _uiState.update {
                    it.copy(
                        lastAckOrError = text(
                            R.string.message_send_failed,
                            "WAVE:SET -> WAVE:START",
                            error.message ?: text(R.string.common_not_available),
                        ),
                    ).syncWaveControlFlags()
                }
            }
        }
    }

    fun sendWaveStop() {
        liveWaveParamSendJob?.cancel()
        waveLifecycleCommandGate.invalidateForStop()
        wavePendingLifecycleStore.beginStop()
        lastRequestedWaveParams = null
        stagePendingWaveStopCompletion(
            result = "NORMAL_STOP",
            stopReason = "USER_STOP",
            stopSource = "USER_MANUAL_OTHER",
        )
        _uiState.update {
            it.copy(
                testSessionNotice = text(R.string.test_session_notice_stopped_manual),
            ).syncWaveControlFlags()
        }
        publishTestSessionPanel(force = true)
        viewModelScope.launch {
            runCatching {
                client.send(Command.WaveStop)
            }.onSuccess {
                schedulePendingWaveTruthRefresh("WAVE_STOP_SENT")
                _uiState.update {
                    it.copy(lastAckOrError = text(R.string.message_sent, "WAVE:STOP"))
                }
            }.onFailure { error ->
                cancelPendingWaveStop("STOP_SEND_FAILURE")
                _uiState.update {
                    it.copy(
                        lastAckOrError = text(
                            R.string.message_send_failed,
                            "WAVE:STOP",
                            error.message ?: text(R.string.common_not_available),
                        ),
                    )
                }
            }
        }
    }

    private fun handleCalibrationPoint(event: Event.CalibrationPoint, epoch: Long, write: BleWriteStamp?) {
        val request = pendingCapture ?: return
        if (!request.matches(epoch, write)) return
        pendingCapture = null
        calibrationCaptureTimeoutJob?.cancel()
        val state = _uiState.value
        if (!request.accepts(state, event)) {
            _uiState.update { it.copy(captureStatus = captureFeedback(
                CaptureFeedbackKind.FAILURE, text(R.string.capture_status_invalid_sample),
            )) }
            return
        }
        val point = CalibrationPointUi(
            index = event.index,
            timestampMs = event.timestampMs,
            distanceMm = event.distanceMm,
            referenceWeightKg = event.referenceWeightKg,
            predictedWeightKg = event.predictedWeightKg,
            liveWeightKg = event.predictedWeightKg,
            stableWeightKg = event.predictedWeightKg,
            captureRoute = CalibrationCaptureRouteUi.DEVICE_STABLE_CAPTURE,
            visibleSampleValid = event.validFlag,
            stableFlag = event.stableFlag,
            validFlag = event.validFlag,
            raw = event.raw,
        )
        val nextPointCount = state.calibrationPoints.size + 1
        _uiState.update { current ->
            calibrationSessionStore.appendPoint(
                state = current,
                point = point,
                captureStatus = captureFeedback(
                    kind = CaptureFeedbackKind.SUCCESS,
                    message = text(
                        R.string.capture_status_recorded,
                        nextPointCount,
                        point.index ?: nextPointCount,
                    ),
                    rawReason = point.captureRoute.name,
                ),
                lastAckOrError = text(
                    R.string.message_calibration_point_recorded_with_count,
                    nextPointCount,
                ),
            )
        }
        persistSessions()
        appendSystemLog("[CAL_UI] pointRecorded count=${_uiState.value.calibrationPoints.size}")
        _uiState.value.latestCalibrationPoint?.let { point ->
            appendSystemLog(buildCalibrationCaptureResultLog(result = "success", point = point))
        }
    }

    fun sendCalibrationCapture() {
        val state = _uiState.value
        appendSystemLog(buildCapturePreconditionLog(state))
        val primaryRoute = state.protocolMode == ProtocolMode.PRIMARY
        val route = if (primaryRoute) {
            CalibrationCaptureRouteUi.DEVICE_STABLE_CAPTURE
        } else {
            CalibrationCaptureRouteUi.APP_LIVE_SNAPSHOT
        }
        appendSystemLog(buildCalibrationCaptureAttemptLog(state, route = route.name))
        pendingCapture?.let { pending ->
            val pendingReferenceWeight = pending.referenceKg
            _uiState.update {
                it.copy(
                    lastAckOrError = text(
                        R.string.capture_status_pending,
                        pendingReferenceWeight,
                    ),
                )
            }
            return
        }
        if (!state.profileHistoryReady || !state.deviceConfigVerified || !state.canCaptureCalibrationPoint) {
            appendSystemLog(
                buildCalibrationCaptureFailureLog(
                    state = state,
                    route = route.name,
                    reason = "PRECONDITION_NOT_MET",
                ),
            )
            _uiState.update {
                it.copy(
                    lastAckOrError = describeCaptureUnavailable(state),
                    captureStatus = captureFeedback(
                        kind = CaptureFeedbackKind.FAILURE,
                        message = describeCaptureUnavailable(state),
                    ),
                )
            }
            return
        }
        val referenceWeight = state.captureReferenceInput.toFloatOrNull()
        if (referenceWeight == null || !referenceWeight.isFinite() || referenceWeight < 0.0f) {
            appendSystemLog(
                buildCalibrationCaptureFailureLog(
                    state = state,
                    route = route.name,
                    reason = "INVALID_REFERENCE_WEIGHT",
                ),
            )
            _uiState.update {
                it.copy(
                    lastAckOrError = text(R.string.message_invalid_capture_reference),
                    captureStatus = captureFeedback(
                        kind = CaptureFeedbackKind.FAILURE,
                        message = text(R.string.capture_status_invalid_reference),
                        rawReason = "INVALID_REFERENCE_WEIGHT",
                    ),
                )
            }
            return
        }

        if (primaryRoute) {
            val epoch = client.currentConnectionEpoch ?: return
            val request = PendingCalibrationCapture(epoch, state.deviceIdentity ?: return, state.calibrationSetup(), referenceWeight)
            pendingCapture = request
            calibrationCaptureTimeoutJob?.cancel()
            calibrationCaptureTimeoutJob = viewModelScope.launch {
                delay(CALIBRATION_REQUEST_TIMEOUT_MS)
                if (pendingCapture !== request) return@launch
                pendingCapture = null
                appendSystemLog("[CAL_UI] capture timeout after ${CALIBRATION_REQUEST_TIMEOUT_MS}ms")
                _uiState.update { it.copy(
                    lastAckOrError = text(R.string.capture_status_timeout),
                    captureStatus = captureFeedback(
                        kind = CaptureFeedbackKind.FAILURE,
                        message = text(R.string.capture_status_timeout),
                        rawReason = "TIMEOUT",
                    ),
                ) }
            }
            _uiState.update {
                it.copy(
                    captureStatus = captureFeedback(
                        kind = CaptureFeedbackKind.PENDING,
                        message = text(R.string.capture_status_pending, referenceWeight),
                        rawReason = route.name,
                    ),
                    lastAckOrError = text(R.string.capture_status_pending, referenceWeight),
                )
            }
            appendSystemLog("[CAL_CAPTURE] send CAL:CAPTURE reference_weight=$referenceWeight route=${route.name}")
            viewModelScope.launch {
                runCatching {
                    client.sendTracked(Command.CalibrationCapture(referenceWeight), epoch) { request.write = it }
                }.onSuccess {
                    if (pendingCapture === request) _uiState.update { it.copy(lastAckOrError = text(R.string.message_sent, "CAL:CAPTURE")) }
                }.onFailure { error ->
                    if (pendingCapture !== request) return@onFailure
                    pendingCapture = null
                    calibrationCaptureTimeoutJob?.cancel()
                    calibrationCaptureTimeoutJob = null
                    _uiState.update {
                        it.copy(
                            lastAckOrError = text(
                                R.string.message_send_failed,
                                "CAL:CAPTURE",
                                error.message ?: text(R.string.common_not_available),
                            ),
                            captureStatus = captureFeedback(
                                kind = CaptureFeedbackKind.FAILURE,
                                message = text(
                                    R.string.capture_status_send_failed,
                                    error.message ?: text(R.string.common_not_available),
                                ),
                                rawReason = "SEND_FAILED",
                            ),
                        )
                    }
                }
            }
            return
        }

        // Legacy fallback: retain an explicit APP snapshot route, but it is
        // never allowed to masquerade as a device-stable point.
        val liveDistanceMm = state.distance
        if (liveDistanceMm == null || !liveDistanceMm.isFinite()) {
            appendSystemLog(
                buildCalibrationCaptureFailureLog(
                    state = state,
                    route = route.name,
                    reason = "NO_LIVE_DISTANCE",
                ),
            )
            _uiState.update {
                it.copy(
                    lastAckOrError = text(R.string.capture_unavailable_no_live_distance),
                    captureStatus = captureFeedback(
                        kind = CaptureFeedbackKind.FAILURE,
                        message = text(R.string.capture_unavailable_no_live_distance),
                    ),
                )
            }
            return
        }

        val nextIndex = state.calibrationPoints.size + 1
        val point = CalibrationPointUi(
            index = nextIndex,
            timestampMs = System.currentTimeMillis(),
            // Formal EVT:STREAM distance is already physical millimetres.
            // Do not apply the legacy runtime-unit x100 conversion here.
            distanceMm = liveDistanceMm,
            referenceWeightKg = referenceWeight,
            predictedWeightKg = state.weight,
            liveWeightKg = state.weight,
            stableWeightKg = state.stableWeight,
            captureRoute = route,
            visibleSampleValid = hasVisibleCaptureQuality(state),
            stableFlag = state.stableWeightActive,
            validFlag = true,
        )

        appendSystemLog(
            "[CAL_APP] record clicked route=APP_LIVE_SNAPSHOT recording=${state.isRecording} connected=${state.isConnected} stableVisible=${state.stableWeightActive} refValid=${isCaptureReferenceValid(state.captureReferenceInput)} distancePresent=${hasCaptureDistanceSnapshot(state)}",
        )
        _uiState.update { current ->
            val nextPointCount = current.calibrationPoints.size + 1
            calibrationSessionStore.appendPoint(
                state = current,
                point = point,
                captureStatus = captureFeedback(
                    kind = CaptureFeedbackKind.SUCCESS,
                    message = text(
                        R.string.capture_status_recorded,
                        nextPointCount,
                        point.index ?: nextPointCount,
                    ),
                    rawReason = point.captureRoute.name,
                ),
                lastAckOrError = text(
                    R.string.message_calibration_point_recorded_with_count,
                    nextPointCount,
                ),
            )
        }
        persistSessions()
        appendSystemLog(
            "[CAL_APP] point appended count=${_uiState.value.calibrationPoints.size} distance_mm=${point.distanceMm} ref=${point.referenceWeightKg} stableVisible=${point.stableFlag} route=${point.captureRoute.name}",
        )
        appendSystemLog(buildCalibrationCaptureResultLog(result = "success", point = point))
        appendSystemLog("[CAL_APP] fit dataset size=${_uiState.value.comparisonResult?.sampleCount ?: 0}")
    }

    fun sendCalibrationGetModel() {
        sendCommand(Command.CalibrationGetModel, "CAL:GET_MODEL")
    }

    private fun requestCalibrationModelAfterEmptyReadback(epoch: Long) {
        if (client.currentConnectionEpoch != epoch || !_uiState.value.isConnected ||
            emptyModelRefreshEpoch != epoch || emptyModelQuerySent ||
            _uiState.value.emptyModelReadbackNeedsReconnect
        ) return
        // EMPTY:GET is the receive-order barrier for any older CAL_MODEL reply.
        // The firmware's new model truth is requested only after that GET.
        emptyModelQuerySent = true
        emptyModelReadbackTimeoutJob?.cancel()
        emptyModelReadbackTimeoutJob = viewModelScope.launch {
            delay(CALIBRATION_REQUEST_TIMEOUT_MS)
            if (!shouldFailEmptyModelReadbackOnTimeout(
                    refreshEpoch = emptyModelRefreshEpoch,
                    replyEpoch = epoch,
                    currentEpoch = client.currentConnectionEpoch,
                    querySent = emptyModelQuerySent,
                    pending = _uiState.value.emptyModelReadbackPending,
                )
            ) return@launch
            appendSystemLog("[CAL_UI] empty_model_readback_timeout epoch=$epoch after ${CALIBRATION_REQUEST_TIMEOUT_MS}ms")
            _uiState.update { it.copy(
                emptyModelReadbackNeedsReconnect = true,
                lastAckOrError = text(R.string.message_model_empty_readback_reconnect),
            ) }
        }
        viewModelScope.launch {
            runCatching { client.send(Command.CalibrationGetModel, expectedEpoch = epoch) }
                .onFailure { error ->
                    if (client.currentConnectionEpoch == epoch && emptyModelRefreshEpoch == epoch) {
                        emptyModelQuerySent = false
                        emptyModelReadbackTimeoutJob?.cancel()
                        emptyModelReadbackTimeoutJob = null
                        _uiState.update { it.copy(
                            emptyModelReadbackNeedsReconnect = true,
                            lastAckOrError = text(R.string.message_model_empty_readback_reconnect),
                        ) }
                        appendSystemLog("[CAL_UI] empty_model_readback_send_failed reason=${error.message ?: "UNKNOWN"}")
                    }
                }
        }
    }

    /** Probe/read the device-owned empty-distance record. Local cache is never promoted to SET. */
    fun sendEmptyDistanceGet() {
        val state = _uiState.value
        val epoch = client.currentConnectionEpoch ?: return
        val mutationSerial = emptyMutationSerial
        val refreshPendingAtSend = emptyModelRefreshEpoch == epoch
        if (!state.isConnected || state.protocolMode != ProtocolMode.PRIMARY ||
            !state.deviceConfigVerified || state.deviceIdentity == null ||
            state.devicePlatformModel != PlatformModel.PLUS ||
            state.deviceSensorProfile == null || state.deviceSensorProfile == SensorProfile.NONE
        ) return
        appendSystemLog("[EMPTY_DISTANCE_UI] request EMPTY:GET")
        if (state.maintenance.repairSupported) {
            verifiedEmptyRead?.cancel()
            verifiedEmptyRead = viewModelScope.launch {
                val reply = try {
                    client.emptyDistanceAndAwaitReply(Command.EmptyDistanceGet, epoch)
                } catch (error: Exception) {
                    if (error is CancellationException && error !is TimeoutCancellationException) throw error
                    Event.ProfileEmptyDistanceResult("GET", false, null, null, null, null, null, null,
                        null, "READ_FAILED", error.message.orEmpty())
                }
                if (client.currentConnectionEpoch == epoch && mutationSerial == emptyMutationSerial &&
                    _uiState.value.deviceConfigGeneration == state.deviceConfigGeneration &&
                    _uiState.value.deviceSensorProfile == state.deviceSensorProfile
                ) handleProfileEmptyDistanceResult(reply, epoch)
            }
            return
        }
        viewModelScope.launch {
            runCatching { client.send(Command.EmptyDistanceGet, expectedEpoch = epoch) }
                .onFailure { error ->
                    appendSystemLog("[EMPTY_DISTANCE_UI] get_send_failed reason=${error.message ?: "UNKNOWN"}")
                    if (!isCurrentEmptyVerificationGet(
                            epoch, mutationSerial, refreshPendingAtSend,
                            client.currentConnectionEpoch, emptyMutationSerial, emptyModelRefreshEpoch,
                        )
                    ) {
                        return@onFailure
                    }
                    profileEmptyReadFailedEpoch = epoch
                    profileEmptyTransaction.clear()
                    emptyDistanceTimeoutJob?.cancel()
                    emptyModelReadbackTimeoutJob?.cancel()
                    emptyModelReadbackTimeoutJob = null
                    emptyModelInvalidatedEpoch = epoch
                    pendingEmptyDistancePreviousConfirmedMm = null
                    _uiState.update {
                        calibrationSessionStore.markEmptyVerificationNeedsReconnect(it.copy(
                            emptyDistance = EmptyDistanceState(status = EmptyDistanceStatusUi.INVALID),
                            deviceEmptyRevision = null,
                            lastAckOrError = text(
                                R.string.message_send_failed,
                                "EMPTY:GET",
                                error.message ?: text(R.string.common_not_available),
                            ),
                        ))
                    }
                }
        }
    }

    private suspend fun writeEmptyCommand(command: Command, epoch: Long, mutation: Long) {
        if (!_uiState.value.maintenance.repairSupported) {
            client.send(command, expectedEpoch = epoch)
            return
        }
        val reply = client.emptyDistanceAndAwaitReply(command, epoch)
        if (client.currentConnectionEpoch == epoch && emptyMutationSerial == mutation &&
            profileEmptyTransaction.isPending) handleProfileEmptyDistanceResult(reply, epoch)
    }

    fun sendEmptyDistanceSet() {
        val state = _uiState.value
        val epoch = client.currentConnectionEpoch
        val identity = state.deviceIdentity
        val profile = state.deviceSensorProfile
        val generation = state.deviceConfigGeneration
        val revision = state.deviceEmptyRevision
        val rebuild = state.canRebuildEmptyRecord()
        val distanceMm = state.distance?.takeIf { state.profileDistanceReady && state.distanceValid &&
            state.streamSubscriptionConfirmed && it.isFinite() && it > 0f }
        if (distanceMm == null || profile == null || profile == SensorProfile.NONE) {
            _uiState.update { it.copy(lastAckOrError = text(R.string.empty_distance_requires_live_value)) }
            return
        }
        if (!state.isConnected || state.protocolMode != ProtocolMode.PRIMARY ||
            !state.deviceConfigVerified || state.devicePlatformModel != PlatformModel.PLUS ||
            identity == null || generation == null || epoch == null || !state.canEditDeviceEmpty() ||
            profileEmptyTransaction.isPending || profileConfigTransaction.isPending ||
            (!rebuild && isEmptyModelReadbackPending(emptyModelRefreshEpoch, epoch)) ||
            awaitingModelWriteResult || awaitingModelReadback
        ) {
            _uiState.update { it.copy(lastAckOrError = text(R.string.empty_distance_requires_primary)) }
            return
        }
        if (rebuild) profileEmptyReadFailedEpoch = null
        profileEmptyTransaction.start(identity, epoch, profile, generation, "SET_CURRENT", revision)
        val mutationSerial = ++emptyMutationSerial
        emptyModelRefreshEpoch = epoch
        emptyModelQuerySent = false
        val now = System.currentTimeMillis()
        pendingEmptyDistancePreviousConfirmedMm = state.emptyDistance.confirmedDistanceMm
        _uiState.update {
            calibrationSessionStore.markModelUnverifiedForEmptyMutation(
                calibrationSessionStore.markEmptyDistancePending(
                    state = it,
                    distanceMm = distanceMm,
                    backend = it.sensorBackend,
                    toleranceMm = it.emptyDistance.toleranceMm,
                    nowMs = now,
                ).copy(lastAckOrError = text(R.string.empty_distance_status_pending)),
            )
        }
        emptyDistanceTimeoutJob?.cancel()
        emptyDistanceTimeoutJob = viewModelScope.launch {
            delay(CALIBRATION_REQUEST_TIMEOUT_MS)
            if (!isCurrentEmptyMutation(epoch, mutationSerial, client.currentConnectionEpoch,
                    emptyMutationSerial, profileEmptyTransaction.isPending)
            ) return@launch
            profileEmptyTransaction.clear()
            emptyModelInvalidatedEpoch = epoch
            appendSystemLog("[EMPTY_DISTANCE_UI] set timeout after ${CALIBRATION_REQUEST_TIMEOUT_MS}ms")
            _uiState.update {
                it.copy(
                    emptyDistance = it.emptyDistance.copy(status = EmptyDistanceStatusUi.INVALID),
                    lastAckOrError = text(R.string.empty_distance_status_timeout),
                )
            }
            sendEmptyDistanceGet()
        }
        appendSystemLog("[EMPTY_DISTANCE_UI] set_current_requested display_distance_mm=$distanceMm profile=$profile generation=$generation")
        viewModelScope.launch {
            runCatching { writeEmptyCommand(Command.EmptyDistanceSetCurrent, epoch, mutationSerial) }
                .onSuccess {
                    if (isCurrentEmptyMutation(epoch, mutationSerial, client.currentConnectionEpoch,
                            emptyMutationSerial, profileEmptyTransaction.isPending)) {
                        _uiState.update { it.copy(lastAckOrError = text(R.string.message_sent, "EMPTY:SET_CURRENT")) }
                    }
                }
                .onFailure { error ->
                    if (!isCurrentEmptyMutation(epoch, mutationSerial, client.currentConnectionEpoch,
                            emptyMutationSerial, profileEmptyTransaction.isPending)) return@onFailure
                    profileEmptyTransaction.clear()
                    emptyModelInvalidatedEpoch = epoch
                    emptyDistanceTimeoutJob?.cancel()
                    emptyDistanceTimeoutJob = null
                    pendingEmptyDistancePreviousConfirmedMm = null
                    _uiState.update {
                        it.copy(
                            emptyDistance = it.emptyDistance.copy(status = EmptyDistanceStatusUi.INVALID),
                            lastAckOrError = text(
                                R.string.message_send_failed,
                                "EMPTY:SET_CURRENT",
                                error.message ?: text(R.string.common_not_available),
                            ),
                        )
                    }
                    sendEmptyDistanceGet()
                }
        }
    }

    fun sendEmptyDistanceClear() {
        val state = _uiState.value
        val epoch = client.currentConnectionEpoch
        val identity = state.deviceIdentity
        val profile = state.deviceSensorProfile
        val generation = state.deviceConfigGeneration
        val revision = state.deviceEmptyRevision
        val rebuild = state.canRebuildEmptyRecord()
        if (!state.isConnected || state.protocolMode != ProtocolMode.PRIMARY ||
            !state.deviceConfigVerified || state.devicePlatformModel != PlatformModel.PLUS ||
            profile == null || profile == SensorProfile.NONE || identity == null || generation == null ||
            epoch == null || !state.canEditDeviceEmpty() ||
            profileEmptyTransaction.isPending ||
            profileConfigTransaction.isPending || awaitingModelWriteResult || awaitingModelReadback ||
            (!rebuild && isEmptyModelReadbackPending(emptyModelRefreshEpoch, epoch)) ||
            (!rebuild && state.emptyDistance.confirmedDistanceMm == null) || state.waveOutputActive
        ) {
            _uiState.update { it.copy(lastAckOrError = text(R.string.empty_distance_requires_primary)) }
            return
        }
        if (rebuild) profileEmptyReadFailedEpoch = null
        profileEmptyTransaction.start(identity, epoch, profile, generation, "CLEAR", revision)
        val mutationSerial = ++emptyMutationSerial
        emptyModelRefreshEpoch = epoch
        emptyModelQuerySent = false
        pendingEmptyDistancePreviousConfirmedMm = state.emptyDistance.confirmedDistanceMm
        _uiState.update {
            calibrationSessionStore.markModelUnverifiedForEmptyMutation(it.copy(
                emptyDistance = it.emptyDistance.copy(
                    status = EmptyDistanceStatusUi.PENDING,
                    source = EmptyDistanceSourceUi.USER_SET,
                    updatedAtMs = System.currentTimeMillis(),
                ),
                lastAckOrError = text(R.string.empty_distance_status_pending),
            ))
        }
        emptyDistanceTimeoutJob?.cancel()
        emptyDistanceTimeoutJob = viewModelScope.launch {
            delay(CALIBRATION_REQUEST_TIMEOUT_MS)
            if (!isCurrentEmptyMutation(epoch, mutationSerial, client.currentConnectionEpoch,
                    emptyMutationSerial, profileEmptyTransaction.isPending)
            ) return@launch
            profileEmptyTransaction.clear()
            emptyModelInvalidatedEpoch = epoch
            appendSystemLog("[EMPTY_DISTANCE_UI] clear timeout after ${CALIBRATION_REQUEST_TIMEOUT_MS}ms")
            _uiState.update {
                it.copy(
                    emptyDistance = it.emptyDistance.copy(status = EmptyDistanceStatusUi.INVALID),
                    lastAckOrError = text(R.string.empty_distance_status_timeout),
                )
            }
            sendEmptyDistanceGet()
        }
        appendSystemLog("[EMPTY_DISTANCE_UI] clearRequested")
        viewModelScope.launch {
            runCatching { writeEmptyCommand(Command.EmptyDistanceClear, epoch, mutationSerial) }
                .onSuccess {
                    if (isCurrentEmptyMutation(epoch, mutationSerial, client.currentConnectionEpoch,
                            emptyMutationSerial, profileEmptyTransaction.isPending)) {
                        _uiState.update { it.copy(lastAckOrError = text(R.string.message_sent, "EMPTY:CLEAR")) }
                    }
                }
                .onFailure { error ->
                    if (!isCurrentEmptyMutation(epoch, mutationSerial, client.currentConnectionEpoch,
                            emptyMutationSerial, profileEmptyTransaction.isPending)) return@onFailure
                    profileEmptyTransaction.clear()
                    emptyModelInvalidatedEpoch = epoch
                    emptyDistanceTimeoutJob?.cancel()
                    emptyDistanceTimeoutJob = null
                    pendingEmptyDistancePreviousConfirmedMm = null
                    _uiState.update {
                        it.copy(
                            emptyDistance = it.emptyDistance.copy(status = EmptyDistanceStatusUi.INVALID),
                            lastAckOrError = text(
                                R.string.message_send_failed,
                                "EMPTY:CLEAR",
                                error.message ?: text(R.string.common_not_available),
                            ),
                        )
                    }
                    sendEmptyDistanceGet()
                }
        }
    }

    fun sendCalibrationClearWeightModel() {
        val state = _uiState.value
        val epoch = client.currentConnectionEpoch
        if (!state.isConnected || state.protocolMode != ProtocolMode.PRIMARY || epoch == null ||
            state.calibrationModelMutationBlocked() || profileConfigTransaction.isPending ||
            profileEmptyTransaction.isPending || awaitingModelWriteResult || awaitingModelReadback
        ) {
            _uiState.update { it.copy(lastAckOrError = text(R.string.message_model_requires_primary)) }
            return
        }
        val mutationSerial = ++weightModelClearSerial
        _uiState.update {
            it.copy(
                weightModel = it.weightModel.copy(
                    status = WeightModelStatusUi.PENDING,
                    updatedAtMs = System.currentTimeMillis(),
                ),
                lastAckOrError = text(R.string.weight_model_status_pending),
            )
        }
        weightModelClearTimeoutJob?.cancel()
        weightModelClearTimeoutJob = viewModelScope.launch {
            delay(CALIBRATION_REQUEST_TIMEOUT_MS)
            if (client.currentConnectionEpoch != epoch || weightModelClearSerial != mutationSerial ||
                _uiState.value.weightModel.status != WeightModelStatusUi.PENDING
            ) return@launch
            appendSystemLog("[CAL_UI] clearWeightModel timeout after ${CALIBRATION_REQUEST_TIMEOUT_MS}ms")
            _uiState.update {
                it.copy(
                    weightModel = it.weightModel.copy(status = WeightModelStatusUi.INVALID),
                    lastAckOrError = text(R.string.weight_model_status_timeout),
                )
            }
        }
        appendSystemLog("[CAL_UI] clearWeightModelRequested")
        viewModelScope.launch {
            runCatching { client.send(Command.CalibrationClearWeightModel, expectedEpoch = epoch) }
                .onSuccess {
                    if (client.currentConnectionEpoch != epoch || weightModelClearSerial != mutationSerial ||
                        _uiState.value.weightModel.status != WeightModelStatusUi.PENDING
                    ) return@onSuccess
                    _uiState.update { it.copy(lastAckOrError = text(R.string.message_sent, "CAL:CLEAR_WEIGHT_MODEL")) }
                }
                .onFailure { error ->
                    if (client.currentConnectionEpoch != epoch || weightModelClearSerial != mutationSerial ||
                        _uiState.value.weightModel.status != WeightModelStatusUi.PENDING
                    ) return@onFailure
                    weightModelClearTimeoutJob?.cancel()
                    weightModelClearTimeoutJob = null
                    _uiState.update {
                        it.copy(
                            weightModel = it.weightModel.copy(status = WeightModelStatusUi.INVALID),
                            lastAckOrError = text(
                                R.string.message_send_failed,
                                "CAL:CLEAR_WEIGHT_MODEL",
                                error.message ?: text(R.string.common_not_available),
                            ),
                        )
                    }
                }
        }
    }

    private fun modelReadbackMatches(
        expected: PreparedCalibrationModelUi,
        actual: Event.CalibrationModel,
    ): Boolean {
        if (actual.ready == false || actual.type != expected.type) return false
        fun close(actualValue: Float?, expectedValue: Float, tolerance: Float): Boolean {
            return actualValue != null && actualValue.isFinite() &&
                kotlin.math.abs(actualValue - expectedValue) <= tolerance
        }
        return close(actual.referenceDistance, expected.referenceDistance, 0.0002f) &&
            close(actual.c0, expected.c0, 0.00001f) &&
            close(actual.c1, expected.c1, 0.00001f) &&
            close(actual.c2, expected.c2, 0.00001f)
    }

    private fun beginModelReadback(expected: PreparedCalibrationModelUi) {
        awaitingModelReadback = true
        modelReadbackTimeoutJob?.cancel()
        modelReadbackTimeoutJob = viewModelScope.launch {
            delay(CALIBRATION_REQUEST_TIMEOUT_MS)
            if (!awaitingModelReadback) return@launch
            awaitingModelReadback = false
            pendingModelReadback = null
            appendSystemLog("[CAL_UI] model readback timeout after ${CALIBRATION_REQUEST_TIMEOUT_MS}ms")
            _uiState.update { it.copy(writeModelStatus = writeModelFeedback(
                kind = WriteModelFeedbackKind.FAILURE,
                message = text(R.string.write_model_status_timeout),
                modelType = expected.type,
                rawReason = "READBACK_TIMEOUT",
            )) }
        }
        pendingModelReadback = expected
        _uiState.update {
            it.copy(
                writeModelStatus = writeModelFeedback(
                    kind = WriteModelFeedbackKind.PENDING,
                    message = text(R.string.write_model_status_verifying),
                    modelType = expected.type,
                ),
            )
        }
        appendSystemLog("[CAL_UI] writeModel ack accepted; requesting CAL:GET_MODEL for readback")
        viewModelScope.launch {
            runCatching { client.send(Command.CalibrationGetModel) }
                .onFailure { error ->
                    awaitingModelReadback = false
                    modelReadbackTimeoutJob?.cancel()
                    modelReadbackTimeoutJob = null
                    pendingModelReadback = null
                    val reason = "READBACK_SEND_FAILED"
                    appendSystemLog("[CAL_UI] readback result=failure reason=${error.message ?: reason}")
                    _uiState.update {
                        it.copy(
                            lastAckOrError = text(
                                R.string.message_send_failed,
                                "CAL:GET_MODEL",
                                error.message ?: text(R.string.common_not_available),
                            ),
                            writeModelStatus = writeModelFeedback(
                                kind = WriteModelFeedbackKind.FAILURE,
                                message = text(
                                    R.string.write_model_status_failure_with_reason,
                                    formatModelWriteFailure(reason),
                                ),
                                modelType = expected.type,
                                rawReason = reason,
                            ),
                        )
                    }
                }
        }
    }

    fun sendCalibrationSetModel() {
        val state = _uiState.value
        if (isEmptyModelReadbackPending(emptyModelRefreshEpoch, client.currentConnectionEpoch)) {
            _uiState.update { it.copy(lastAckOrError = text(
                if (it.emptyModelReadbackNeedsReconnect) R.string.message_model_empty_readback_reconnect
                else R.string.message_model_wait_empty_readback,
            )) }
            return
        }
        if (state.calibrationModelMutationBlocked() || profileConfigTransaction.isPending ||
            profileEmptyTransaction.isPending
        ) {
            _uiState.update { it.copy(lastAckOrError = text(R.string.message_model_write_pending)) }
            return
        }
        val prepared = state.preparedModel ?: calibrationSessionStore.parsePreparedModelFromInputs(
            state = state,
            source = PreparedCalibrationModelSourceUi.MANUAL_OVERRIDE,
        )
        if (prepared == null) {
            _uiState.update {
                it.copy(
                    lastAckOrError = text(R.string.message_invalid_model_values),
                    writeModelStatus = writeModelFeedback(
                        kind = WriteModelFeedbackKind.FAILURE,
                        message = text(
                            R.string.write_model_status_failure_with_reason,
                            text(R.string.message_invalid_model_values),
                        ),
                    ),
                )
            }
            return
        }
        if (!state.isConnected || state.protocolMode != ProtocolMode.PRIMARY) {
            _uiState.update {
                it.copy(lastAckOrError = text(R.string.message_model_requires_primary))
            }
            return
        }
        if (awaitingModelWriteResult || awaitingModelReadback) {
            _uiState.update {
                it.copy(lastAckOrError = text(R.string.message_model_write_pending))
            }
            return
        }
        if (!calibrationSessionStore.canDeployModel(state, prepared)) {
            _uiState.update {
                it.copy(
                    lastAckOrError = text(R.string.message_model_not_deployable),
                    writeModelStatus = writeModelFeedback(
                        kind = WriteModelFeedbackKind.FAILURE,
                        message = text(R.string.message_model_not_deployable),
                        modelType = prepared.type,
                    ),
                )
            }
            return
        }
        awaitingModelWriteResult = true
        modelWriteTimeoutJob?.cancel()
        modelWriteTimeoutJob = viewModelScope.launch {
            delay(CALIBRATION_REQUEST_TIMEOUT_MS)
            if (!awaitingModelWriteResult) return@launch
            awaitingModelWriteResult = false
            pendingWriteModelType = null
            pendingModelReadback = null
            appendSystemLog("[CAL_UI] model write timeout after ${CALIBRATION_REQUEST_TIMEOUT_MS}ms")
            _uiState.update { it.copy(writeModelStatus = writeModelFeedback(
                kind = WriteModelFeedbackKind.FAILURE,
                message = text(R.string.write_model_status_timeout),
                modelType = it.selectedComparisonModel,
                rawReason = "WRITE_TIMEOUT",
            )) }
        }
        awaitingModelReadback = false
        pendingWriteModelType = prepared.type
        pendingModelReadback = prepared
        _uiState.update {
            calibrationSessionStore.markWeightModelPending(
                state = it,
                model = prepared,
                nowMs = System.currentTimeMillis(),
            ).copy(
                writeModelStatus = writeModelFeedback(
                    kind = WriteModelFeedbackKind.PENDING,
                    message = text(
                        R.string.write_model_status_pending,
                        modelTypeLabel(prepared.type),
                    ),
                    modelType = prepared.type,
                ),
            )
        }
        appendSystemLog(
            "[CAL_UI] writeModel using selectedModel=${prepared.type.name} preparedRef=${prepared.referenceDistance} c0=${prepared.c0} c1=${prepared.c1} c2=${prepared.c2} source=${prepared.source.name}",
        )
        viewModelScope.launch {
            runCatching {
                client.send(
                    Command.CalibrationSetModel(
                        type = prepared.type,
                        referenceDistance = prepared.referenceDistance,
                        c0 = prepared.c0,
                        c1 = prepared.c1,
                        c2 = prepared.c2,
                    ),
                )
            }.onSuccess {
                _uiState.update { it.copy(lastAckOrError = text(R.string.message_sent, "CAL:SET_MODEL")) }
            }.onFailure { error ->
                awaitingModelWriteResult = false
                modelWriteTimeoutJob?.cancel()
                modelWriteTimeoutJob = null
                awaitingModelReadback = false
                pendingWriteModelType = null
                pendingModelReadback = null
                appendSystemLog("[CAL_UI] writeModel result=failure reason=${error.message ?: "send_failed"}")
                _uiState.update {
                    it.copy(
                        lastAckOrError = text(
                            R.string.message_send_failed,
                            "CAL:SET_MODEL",
                            error.message ?: text(R.string.common_not_available),
                        ),
                        writeModelStatus = writeModelFeedback(
                            kind = WriteModelFeedbackKind.FAILURE,
                            message = text(
                                R.string.write_model_status_failure_with_reason,
                                text(
                                    R.string.write_model_status_send_failed_reason,
                                    error.message ?: text(R.string.common_not_available),
                                ),
                            ),
                            modelType = prepared.type,
                            rawReason = error.message,
                        ),
                    )
                }
            }
        }
    }

    fun sendDeviceConfig() {
        val state = _uiState.value
        if (!state.canWriteSelectedPlatformModel()) return
        val model = state.selectedPlatformModel
        if (state.maintenance.repairSupported) {
            writeMaintenanceModel(model, reset = false)
        } else if (state.legacyModelConfirmed) {
            sendLegacyPlatformModel(model)
        } else {
            // Changing the basic model never selects a laser profile implicitly.
            sendProfileConfig(model, SensorProfile.NONE)
        }
    }

    fun resetDeviceModel() {
        if (_uiState.value.canResetPlatformModel()) writeMaintenanceModel(PlatformModel.BASE, reset = true)
    }

    private fun writeMaintenanceModel(model: PlatformModel, reset: Boolean) {
        val epoch = client.currentConnectionEpoch ?: return
        if (profileConfigTransaction.isPending || profileEmptyTransaction.isPending ||
            awaitingModelWriteResult || awaitingModelReadback || awaitingCalibrationZeroResult ||
            pendingCapture != null || profileStreamSubscriptionGate.isPendingFor(epoch)
        ) {
            _uiState.update { it.copy(deviceConfigStatus = text(R.string.device_model_wait_for_transaction)) }
            return
        }
        DemoAcceptanceDiagnostics.event("DEVICE_MODEL_WRITE_REQUEST", "epoch" to epoch,
            "operation" to if (reset) "RESET" else "SET", "target" to model.name)
        stopMotionSamplingIfActive(text(R.string.motion_sampling_status_stopped_manual))
        flushPendingProfileHistory()?.let { profileHistoryFlushJob = it }
        profileHistoryLoadJob?.cancel()
        profileHistoryOwner = null
        motionSamplingSessionStore = null
        profileStreamSubscriptionGate.retire()
        profileSnapshotRefreshGate.arm(epoch)
        profileDistanceExpiryJob?.cancel()
        resetMeasurementDisplayState()
        _uiState.update { state ->
            state.awaitingConfigurationReadback().copy(
                confirmedPlatformModel = null,
                modelSelectionMade = false, modelWriteError = null,
                maintenance = state.maintenance.copy(records = null, recordStatus = DeviceReadStatus.READING),
                deviceConfigStatus = text(R.string.device_model_write_pending, model.name),
            )
        }
        maintenanceJob = viewModelScope.launch {
            val records = try {
                client.modelMaintenance.writeAndReadBack(epoch, model, reset)
            } catch (error: Exception) {
                if (error is CancellationException && error !is TimeoutCancellationException) throw error
                if (client.currentConnectionEpoch != epoch) return@launch
                DemoAcceptanceDiagnostics.event("DEVICE_MODEL_WRITE_UNCONFIRMED", "epoch" to epoch,
                    "target" to model.name, "reason" to error.message)
                appendSystemLog("[DEVICE_MODEL] unconfirmed target=${model.name} reason=${error.message}")
                // A lost ACK can follow a committed write. Retry only reads the hardware.
                maintenanceEpoch = null
                _uiState.update { it.copy(
                    isDeviceConfigWritePending = false, profileRuntimeRefreshPending = false,
                    maintenance = it.maintenance.copy(recordStatus = DeviceReadStatus.FAILED),
                    modelWriteError = text(R.string.device_model_unconfirmed_reason, error.message ?: "READ_FAILED"),
                    modelReadRetryAvailable = true, deviceConfigStatus = text(R.string.device_model_readback_failed),
                ) }
                retryDeviceModelRead()
                return@launch
            }
            if (client.currentConnectionEpoch != epoch) return@launch
            _uiState.update { it.copy(
                isDeviceConfigWritePending = false, confirmedPlatformModel = model,
                selectedPlatformModel = model, devicePlatformModel = model,
                maintenance = it.maintenance.copy(records = records, recordStatus = DeviceReadStatus.VALUE),
                deviceConfigStatus = text(R.string.device_model_confirmed, model.name),
            ) }
            logModelRecords(epoch, records, "WRITE_VERIFIED")
            appendSystemLog("[DEVICE_MODEL] verified target=${model.name} epoch=$epoch")
            // Rebuild profile, identity, readiness and measurement state from this device.
            beginModelDiscovery(epoch)
        }
    }

    private fun sendLegacyPlatformModel(model: PlatformModel) {
        val epoch = client.currentConnectionEpoch ?: return
        val laserInstalled = model == PlatformModel.PLUS
        _uiState.update {
            it.copy(
                isDeviceConfigWritePending = true,
                protectionWriteFeedback = null,
                deviceConfigStatus = text(R.string.device_model_write_pending, model.name),
            )
        }
        DemoAcceptanceDiagnostics.event(
            "DEVICE_CONFIG_SET_REQUESTED",
            "model" to model.name,
            "protocol" to "legacy",
            "epoch" to epoch,
        )
        legacyModelWriteJob = viewModelScope.launch {
            try {
                client.setLegacyPlatformModelAndReadBack(model, epoch)
                if (client.currentConnectionEpoch != epoch || !_uiState.value.isConnected) return@launch
                profileSnapshotRefreshGate.arm(epoch)
                _uiState.update {
                    it.copy(
                        confirmedPlatformModel = model,
                        profileRuntimeRefreshPending = true,
                        deviceState = DeviceState.UNKNOWN,
                        devicePlatformModel = model,
                        selectedPlatformModel = model,
                        deviceLaserInstalled = laserInstalled,
                        selectedLaserInstalled = laserInstalled,
                        deviceLaserAvailable = null,
                        deviceStartReady = null,
                        deviceBaselineReady = null,
                        showLaserFaultDialog = false,
                        isDeviceConfigWritePending = false,
                        deviceConfigStatus = text(R.string.device_model_confirmed, model.name),
                    ).syncWaveControlFlags()
                }
                DemoAcceptanceDiagnostics.event(
                    "DEVICE_CONFIG_VERIFIED",
                    "model" to model.name,
                    "protocol" to "legacy",
                    "epoch" to epoch,
                )
                scheduleProfileRuntimeRefreshTimeout(epoch)
                requestProfileSnapshotRefresh(epoch)
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                if (client.currentConnectionEpoch != epoch || !_uiState.value.isConnected) return@launch
                DemoAcceptanceDiagnostics.event(
                    "DEVICE_CONFIG_UNCONFIRMED",
                    "model" to model.name,
                    "epoch" to epoch,
                    "reason" to error.message,
                )
                // A lost reply can follow a successful write. Read again before allowing another SET.
                _uiState.update {
                    it.copy(
                        confirmedPlatformModel = null,
                        deviceState = DeviceState.UNKNOWN,
                        deviceStartReady = null,
                        deviceBaselineReady = null,
                        devicePlatformModel = null,
                        deviceLaserAvailable = null,
                        legacyModelConfirmed = false,
                        isDeviceConfigWritePending = false,
                        modelReadRetryAvailable = true,
                        deviceConfigStatus = text(R.string.device_model_readback_failed),
                    ).syncWaveControlFlags()
                }
            }
        }
    }

    fun sendSensorProfileConfig() {
        val state = _uiState.value
        if (!state.canWriteSelectedSensorProfile()) return
        sendProfileConfig(PlatformModel.PLUS, state.selectedSensorProfile)
    }

    private fun UiState.awaitingConfigurationReadback(): UiState = copy(
        isDeviceConfigWritePending = true,
        deviceState = DeviceState.UNKNOWN,
        protectionWriteFeedback = null,
        deviceConfigVerified = false,
        profileRuntimeRefreshPending = true,
        profileHistoryReady = false,
        profileDistanceReady = false,
        profileDistanceFault = false,
        streamSubscriptionConfirmed = false,
        deviceStartReady = null,
        deviceBaselineReady = null,
        // Runtime laser truth belongs to the new device configuration.  Do not
        // carry Base's old false value into a Plus readback notification.
        deviceLaserAvailable = null,
        deviceProtectionDegraded = null,
        distance = null,
        weight = null,
        ma12 = null,
        measurementValid = false,
        distanceValid = false,
        weightValid = false,
        sensorBackend = null,
        lastMeasurementSequence = null,
        telemetryPoints = emptyList(),
        emptyDistance = EmptyDistanceState(),
        deviceEmptyRevision = null,
        weightModel = WeightModelState(),
        weightModelClearSupported = null,
        latestModel = null,
        writeModelStatus = null,
        calibrationPoints = emptyList(),
        latestCalibrationPoint = null,
        preparedModel = null,
        comparisonResult = null,
        motionSamplingSession = null,
        showLaserFaultDialog = false,
    )

    private fun sendProfileConfig(platformModel: PlatformModel, sensorProfile: SensorProfile) {
        val state = _uiState.value
        val epoch = client.currentConnectionEpoch
        val identity = state.deviceIdentity
        val generation = state.deviceConfigGeneration
        if (!state.isConnected || state.protocolMode != ProtocolMode.PRIMARY ||
            !state.deviceConfigVerified || state.calibrationModelMutationBlocked() ||
            identity == null || generation == null || epoch == null ||
            profileConfigTransaction.isPending || profileEmptyTransaction.isPending ||
            awaitingModelWriteResult || awaitingModelReadback
        ) {
            _uiState.update {
                it.copy(lastAckOrError = text(R.string.device_config_status_requires_primary))
            }
            return
        }
        if ((platformModel == PlatformModel.BASE && sensorProfile != SensorProfile.NONE) ||
            platformModel !in setOf(PlatformModel.BASE, PlatformModel.PLUS)
        ) {
            _uiState.update {
                it.copy(
                    lastAckOrError = text(R.string.device_config_status_conflict),
                    deviceConfigStatus = text(R.string.device_config_status_conflict),
                    isDeviceConfigWritePending = false,
                )
            }
            return
        }
        if (state.waveOutputActive) {
            _uiState.update { it.copy(deviceConfigStatus = "请先停止律动，再切换型号或传感器") }
            return
        }
        DemoAcceptanceDiagnostics.event(
            "DEVICE_CONFIG_SET_REQUESTED",
            "model" to platformModel.name,
            "profile" to sensorProfile.name,
            "epoch" to epoch,
        )
        if (profileStreamSubscriptionGate.isPendingFor(epoch)) {
            _uiState.update { it.copy(deviceConfigStatus = "实时距离订阅尚未完成，请稍后再写入") }
            return
        }
        stopMotionSamplingIfActive(text(R.string.motion_sampling_status_stopped_manual))
        flushPendingProfileHistory()?.let { profileHistoryFlushJob = it }
        profileHistoryLoadJob?.cancel()
        profileHistoryOwner = null
        motionSamplingSessionStore = null
        val requestSerial = profileConfigTransaction.start(
            deviceId = identity,
            connectionEpoch = epoch,
            model = platformModel,
            profile = sensorProfile,
            previousGeneration = generation,
            allowSameGeneration = platformModel == state.devicePlatformModel &&
                sensorProfile == state.deviceSensorProfile,
        )
        profileRecoveryReadPending = false
        if (emptyModelRefreshEpoch == epoch) {
            emptyModelReadbackTimeoutJob?.cancel()
            emptyModelReadbackTimeoutJob = null
            _uiState.update { it.copy(emptyModelReadbackNeedsReconnect = true) }
        }
        // A profile switch invalidates the firmware's previous STREAM subscription.
        // Retire any in-flight ACK from that subscription before re-subscribing.
        profileStreamSubscriptionGate.retire()
        profileSnapshotRefreshGate.arm(epoch)
        profileDistanceExpiryJob?.cancel()
        resetMeasurementDisplayState()
        _uiState.update { it.awaitingConfigurationReadback().copy(
            deviceConfigStatus = "正在写入 ${platformModel.name}/${sensorProfile.name}，等待设备回读",
        ) }
        scheduleProfileConfigWriteTimeout(epoch, requestSerial)
        viewModelScope.launch {
            runCatching {
                client.send(
                    Command.DeviceSetProfileConfig(platformModel, sensorProfile),
                    expectedEpoch = epoch,
                )
            }.onSuccess {
                if (client.currentConnectionEpoch != epoch ||
                    !profileConfigTransaction.isPendingRequest(epoch, requestSerial)
                ) return@onSuccess
                _uiState.update {
                    it.copy(
                        lastAckOrError = text(R.string.message_sent, "DEVICE:SET_CONFIG"),
                    )
                }
            }.onFailure { error ->
                if (!recoverProfileAfterWriteFailure(
                        epoch, "SEND_FAILED:${error.message ?: "UNKNOWN"}", requestSerial,
                    )
                ) return@onFailure
                _uiState.update {
                    it.copy(
                        lastAckOrError = text(
                            R.string.message_send_failed,
                            "DEVICE:SET_CONFIG",
                            error.message ?: text(R.string.common_not_available),
                        ),
                    )
                }
            }
        }
    }

    fun retryDeviceModelRead() {
        val state = _uiState.value
        val epoch = client.currentConnectionEpoch ?: return
        if (!state.canRetryDeviceModelRead()) return
        if ((state.deviceConfigVerified || state.legacyModelConfirmed) && state.profileRuntimeRefreshPending) {
            profileSnapshotRefreshGate.arm(epoch)
            _uiState.update { it.copy(modelReadRetryAvailable = false, deviceConfigStatus = "正在读取设备状态") }
            scheduleProfileRuntimeRefreshTimeout(epoch)
            if (state.legacyModelConfirmed) requestProfileSnapshotRefresh(epoch)
            else refreshRuntimeAfterProfileWrite()
            return
        }
        if (!state.modelReadRetryAvailable && state.needsEmptyRead()) {
            profileEmptyReadFailedEpoch = null
            emptyModelRefreshEpoch = epoch
            emptyModelQuerySent = false
            _uiState.update { it.copy(emptyDistance = EmptyDistanceState(), emptyModelReadbackNeedsReconnect = false) }
            sendEmptyDistanceGet()
            return
        }
        if (!state.modelReadRetryAvailable) {
            if (state.needsMaintenanceRead()) {
                maintenanceEpoch = null
                afterModelDiscovery(epoch) { if (state.needsDeviceRuntimeRead()) requestSnapshotRefresh() }
            } else requestSnapshotRefresh()
            return
        }
        maintenanceEpoch = null
        beginModelDiscovery(epoch)
    }

    private fun beginModelDiscovery(epoch: Long) {
        val state = _uiState.value
        modelDiscovery.begin(epoch, client.latestWriteSequence)
        profileConfigReadExpiredEpoch = null
        profileRecoveryReadPending = false
        if (state.profileRuntimeRefreshPending) profileSnapshotRefreshGate.arm(epoch)
        _uiState.update { it.copy(
            modelReadRetryAvailable = false, legacyModelConfirmed = false, deviceConfigVerified = false,
            modelReadInProgress = true, modelSelectionMade = false, deviceConfigStatus = "正在读取设备型号",
        ) }
        sendModelDiscoveryQuery(Command.CapabilityQuery, epoch)
    }

    private fun sendModelDiscoveryQuery(command: Command, epoch: Long) {
        val requestedStage = modelDiscovery.stage
        val attempt = modelDiscovery.attempt
        scheduleProfileConfigReadTimeout(epoch)
        viewModelScope.launch {
            try {
                client.send(command, expectedEpoch = epoch)
            } catch (error: Exception) {
                if (error is CancellationException && error !is TimeoutCancellationException) throw error
                if (client.currentConnectionEpoch == epoch && modelDiscovery.attempt == attempt &&
                    modelDiscovery.stage == requestedStage
                ) {
                    failModelRead("型号查询未发出，请重新读取")
                }
            }
        }
    }

    private fun failModelRead(message: String) {
        profileConfigTimeoutJob?.cancel()
        modelDiscovery.fail()
        profileRecoveryReadPending = false
        _uiState.update { it.copy(
            confirmedPlatformModel = null, legacyModelConfirmed = false, deviceConfigVerified = false,
            isDeviceConfigWritePending = false, modelReadRetryAvailable = true, modelReadInProgress = false,
            deviceConfigStatus = message,
        ) }
        appendSystemLog("[DEVICE_CONFIG] read_failed reason=$message")
        client.currentConnectionEpoch?.let { epoch ->
            afterModelDiscovery(epoch) {
                if (_uiState.value.maintenance.repairSupported) {
                    if (_uiState.value.profileRuntimeRefreshPending) {
                        profileSnapshotRefreshGate.arm(epoch)
                        requestProfileSnapshotRefresh(epoch)
                    } else requestSnapshotRefresh()
                }
            }
        }
    }

    private fun logModelRecords(epoch: Long, records: Event.ModelRecords, operation: String) {
        DemoAcceptanceDiagnostics.event("DEVICE_MODEL_RECORDS", "epoch" to epoch, "operation" to operation,
            "active" to records.active, "legacy" to records.legacy, "slot0" to records.slot0,
            "slot1" to records.slot1, "sync" to records.synchronized, "laser_state" to records.laserState)
    }

    private fun afterModelDiscovery(epoch: Long, refreshRecords: Boolean = false, resume: () -> Unit) {
        if (client.currentConnectionEpoch != epoch) return
        val onlyRecords = maintenanceEpoch == epoch && refreshRecords && _uiState.value.maintenance.repairSupported
        if (maintenanceEpoch == epoch && !onlyRecords) {
            val pending = maintenanceJob
            if (_uiState.value.maintenance.reading && pending != null) {
                viewModelScope.launch {
                    pending.join()
                    if (client.currentConnectionEpoch == epoch) resume()
                }
            } else resume()
            return
        }
        maintenanceEpoch = epoch
        _uiState.update { it.copy(maintenance = it.maintenance.copy(reading = true)) }
        maintenanceJob = viewModelScope.launch {
            val result = if (onlyRecords) {
                client.modelMaintenance.refreshRecords(epoch, _uiState.value.maintenance)
            } else client.modelMaintenance.read(epoch, lastConnectionCapabilities?.values?.get("FW"))
            if (client.currentConnectionEpoch != epoch || maintenanceEpoch != epoch) return@launch
            result.records?.let { logModelRecords(epoch, it, "READ") }
            DemoAcceptanceDiagnostics.event("DEVICE_MAINTENANCE_INFO", "epoch" to epoch,
                "fw" to (result.firmware.value ?: result.firmware.status),
                "app_sv" to (result.security.value ?: result.security.status),
                "config_ns" to (result.namespace.value ?: result.namespace.status),
                "record_read" to result.recordStatus)
            _uiState.update { it.copy(
                maintenance = result.copy(
                    reading = false, repairSupported = result.repairSupported || it.maintenance.repairSupported,
                ),
                modelSelectionMade = false,
                protocolMode = if (result.repairSupported) ProtocolMode.PRIMARY else it.protocolMode,
            ) }
            resume()
        }
    }

    private fun handleModelCapabilities(cap: Event.Capabilities, epoch: Long, write: BleWriteStamp?) {
        lastConnectionCapabilities = cap
        if (!modelDiscovery.onCapabilities(epoch, cap, write)) return
        _uiState.update { it.copy(modelReadRetryAvailable = false, deviceConfigStatus = "正在读取设备型号") }
        sendModelDiscoveryQuery(Command.DeviceGetConfig, epoch)
    }

    private fun handleModelReadNack(reason: String, epoch: Long, write: BleWriteStamp?): Boolean {
        if (!modelDiscovery.isConfigReply(epoch, write)) return false
        val model = modelDiscovery.onUnsupported(epoch, reason, write)
        if (model == null) {
            failModelRead("设备未能确认型号（$reason），请重新读取")
            return true
        }
        val laser = model == PlatformModel.PLUS
        profileConfigTimeoutJob?.cancel()
        _uiState.update { it.copy(
            confirmedPlatformModel = model, devicePlatformModel = model, selectedPlatformModel = model,
            deviceLaserInstalled = laser, selectedLaserInstalled = laser, legacyModelConfirmed = true,
            modelReadRetryAvailable = false, modelReadInProgress = false, isDeviceConfigWritePending = false,
            deviceConfigStatus = text(R.string.device_model_confirmed, model.name),
        ) }
        appendSystemLog("[DEVICE_CONFIG] legacy_model_verified model=${model.name} epoch=$epoch")
        DemoAcceptanceDiagnostics.event(
            "DEVICE_CONFIG_VERIFIED",
            "model" to model.name,
            "protocol" to "legacy",
            "operation" to "READ",
            "epoch" to epoch,
        )
        afterModelDiscovery(epoch) {
            requestSnapshotRefresh()
            enableDemoRealtimeStreamIfSupported(lastConnectionCapabilities)
            sendCalibrationGetModel()
        }
        return true
    }

    private fun scheduleProfileConfigReadTimeout(epoch: Long) {
        profileConfigTimeoutJob?.cancel()
        profileConfigReadExpiredEpoch = null
        profileConfigTimeoutJob = viewModelScope.launch {
            delay(CALIBRATION_REQUEST_TIMEOUT_MS)
            if (client.currentConnectionEpoch == epoch && !_uiState.value.deviceConfigVerified) {
                profileConfigReadExpiredEpoch = epoch
                profileRecoveryReadPending = false
                failModelRead("型号读取超时，请重新读取")
                appendSystemLog("[DEVICE_CONFIG] initial_read_timeout epoch=$epoch")
            }
        }
    }

    private fun scheduleProfileConfigWriteTimeout(epoch: Long, requestSerial: Long) {
        profileConfigTimeoutJob?.cancel()
        profileConfigTimeoutJob = viewModelScope.launch {
            delay(CALIBRATION_REQUEST_TIMEOUT_MS)
            if (client.currentConnectionEpoch == epoch &&
                profileConfigTransaction.isPendingRequest(epoch, requestSerial)
            ) {
                recoverProfileAfterWriteFailure(epoch, "SET_GET_TIMEOUT", requestSerial)
                appendSystemLog("[DEVICE_CONFIG] write_timeout epoch=$epoch")
            }
        }
    }

    private fun scheduleProfileRuntimeRefreshTimeout(epoch: Long) {
        profileConfigTimeoutJob?.cancel()
        profileConfigTimeoutJob = viewModelScope.launch {
            delay(CALIBRATION_REQUEST_TIMEOUT_MS)
            if (client.currentConnectionEpoch == epoch && _uiState.value.profileRuntimeRefreshPending) {
                _uiState.update { it.copy(modelReadRetryAvailable = true, deviceConfigStatus = "设备状态回读超时，请重新读取") }
                appendSystemLog("[DEVICE_CONFIG] post_write_snapshot_timeout epoch=$epoch")
            }
        }
    }

    private fun sendProfileConfigGet(epoch: Long) {
        viewModelScope.launch {
            runCatching { client.send(Command.DeviceGetConfig, expectedEpoch = epoch) }
                .onFailure { appendSystemLog("[DEVICE_CONFIG] get_send_failed reason=${it.message ?: "UNKNOWN"}") }
        }
    }

    private fun recoverProfileAfterWriteFailure(
        epoch: Long,
        reason: String,
        requestSerial: Long? = profileConfigTransaction.pendingSerialFor(epoch),
    ): Boolean {
        if (client.currentConnectionEpoch != epoch || requestSerial == null ||
            !profileConfigTransaction.clearIfCurrent(epoch, requestSerial)
        ) return false
        profileConfigTimeoutJob?.cancel()
        profileRecoveryReadPending = true
        _uiState.update { it.copy(isDeviceConfigWritePending = true,
            deviceConfigStatus = "写入未确认，正在重新读取设备实际配置") }
        appendSystemLog("[DEVICE_CONFIG] recovering_after_failure reason=$reason epoch=$epoch")
        scheduleProfileConfigReadTimeout(epoch)
        sendProfileConfigGet(epoch)
        return true
    }

    private fun handleDeviceIdentity(event: Event.DeviceIdentity, epoch: Long, write: BleWriteStamp?) {
        val config = modelDiscovery.onIdentity(epoch, write) ?: return
        _uiState.update { it.copy(deviceIdentity = event.id, deviceConfigStatus = "正在读取设备型号与传感器") }
        appendSystemLog("[DEVICE_CONFIG] identity id=${event.id} version=${event.version} epoch=$epoch")
        DemoAcceptanceDiagnostics.event(
            "DEVICE_IDENTITY_RECEIVED",
            "version" to event.version,
            "epoch" to epoch,
        )
        applyProfileConfigResult(config, epoch)
    }

    private fun handleProfileConfigResult(event: Event.ProfileConfigResult, epoch: Long, write: BleWriteStamp?) {
        modelDiscovery.onProfileEvidence(epoch)
        if (event.operation == "GET" && modelDiscovery.isConfigReply(epoch, write)) {
            if (!event.success) {
                failModelRead("设备配置读取失败（${event.reason ?: "UNKNOWN"}），请重新读取")
                return
            }
            modelDiscovery.awaitIdentity(event)
            sendModelDiscoveryQuery(Command.DeviceIdentityQuery, epoch)
            return
        }
        if (profileConfigReadExpiredEpoch == epoch ||
            (!profileConfigTransaction.isPending && !profileRecoveryReadPending)
        ) return
        applyProfileConfigResult(event, epoch)
    }

    private fun applyProfileConfigResult(event: Event.ProfileConfigResult, epoch: Long) {
        val identity = _uiState.value.deviceIdentity ?: return
        if (!event.success) {
            if (event.operation == "SET") {
                recoverProfileAfterWriteFailure(epoch, "NACK:${event.reason ?: "UNKNOWN"}")
            } else if (event.operation == "GET") {
                profileConfigTimeoutJob?.cancel()
                profileConfigTransaction.clear()
                profileRecoveryReadPending = false
                profileConfigReadExpiredEpoch = epoch
                _uiState.update { it.copy(
                    deviceConfigVerified = false,
                    isDeviceConfigWritePending = false,
                    modelReadRetryAvailable = true,
                    deviceConfigStatus = "设备配置读取失败（${event.reason ?: "UNKNOWN"}），请重新读取",
                ) }
            }
            appendSystemLog("[DEVICE_CONFIG] nack op=${event.operation} reason=${event.reason ?: "UNKNOWN"}")
            return
        }
        if (event.operation == "SET") {
            if (profileConfigTransaction.onSetAck(event, identity, epoch)) {
                appendSystemLog("[DEVICE_CONFIG] set_accepted generation=${event.generation}; requesting GET")
                sendProfileConfigGet(epoch)
            } else {
                appendSystemLog("[DEVICE_CONFIG] ignored_unmatched_set_ack raw=${event.raw}")
            }
            return
        }
        if (event.operation != "GET" || event.schema != 1) return
        if (profileConfigTransaction.isPending &&
            (event.platformModel !in setOf(PlatformModel.BASE, PlatformModel.PLUS) ||
                (event.platformModel == PlatformModel.BASE && event.sensorProfile != SensorProfile.NONE) ||
                event.laserInstalled != (event.platformModel == PlatformModel.PLUS))
        ) {
            appendSystemLog("[DEVICE_CONFIG] rejected_inconsistent_write_readback raw=${event.raw}")
            recoverProfileAfterWriteFailure(epoch, "INCONSISTENT_GET")
            return
        }
        var confirmedWrite = false
        if (profileConfigTransaction.isPending) {
            val confirmation = profileConfigTransaction.onGet(event, identity, epoch) ?: return
            profileConfigTimeoutJob?.cancel()
            appendSystemLog("[DEVICE_CONFIG] write_readback_confirmed id=$identity model=${confirmation.platformModel} profile=${confirmation.sensorProfile} generation=${confirmation.generation} action=stay_connected")
            confirmedWrite = true
        }
        val model = event.platformModel ?: return
        val profile = event.sensorProfile ?: return
        val generation = event.generation ?: return
        if (model !in setOf(PlatformModel.BASE, PlatformModel.PLUS) ||
            (model == PlatformModel.BASE && profile != SensorProfile.NONE) ||
            event.laserInstalled != (model == PlatformModel.PLUS)
        ) {
            appendSystemLog("[DEVICE_CONFIG] rejected_inconsistent_get raw=${event.raw}")
            return
        }
        val refreshSensorRecord = confirmedWrite || profileRecoveryReadPending
        val recoveredWrite = profileRecoveryReadPending || (!confirmedWrite && _uiState.value.profileRuntimeRefreshPending)
        profileRecoveryReadPending = false
        profileConfigTimeoutJob?.cancel()
        val previousConfig = _uiState.value
        val verifiedProfileChanged = hasVerifiedProfileChanged(
                previousModel = previousConfig.devicePlatformModel,
                previousProfile = previousConfig.deviceSensorProfile,
                previousGeneration = previousConfig.deviceConfigGeneration,
                model = model,
                profile = profile,
                generation = generation,
            )
        val runtimeTruthMustBeReRead = !previousConfig.deviceConfigVerified || verifiedProfileChanged
        if (verifiedProfileChanged) {
            // EMPTY invalidation belongs to the previous verified config. The
            // new profile's CAL:GET_MODEL can now report its own ready model.
            emptyModelRefreshEpoch = null
            emptyModelQuerySent = false
            emptyModelInvalidatedEpoch = null
            emptyModelReadbackTimeoutJob?.cancel()
            emptyModelReadbackTimeoutJob = null
        }
        profileEpoch = epoch
        profileEmptyReadFailedEpoch = null
        profileObservedSequence = null
        profileDistanceLastAcceptedAtMs = 0L
        consecutiveProfileSamples = 0
        profileDistanceExpiryJob?.cancel()
        if (!confirmedWrite && !recoveredWrite) startProfileDistanceExpiryWatchdog(epoch)
        _uiState.update { state ->
            state.copy(
                devicePlatformModel = model,
                deviceSensorProfile = profile,
                deviceConfigGeneration = generation,
                deviceConfigVerified = true,
                confirmedPlatformModel = model,
                legacyModelConfirmed = false,
                modelReadInProgress = false,
                modelReadRetryAvailable = false,
                emptyModelReadbackPending = if (verifiedProfileChanged) false else state.emptyModelReadbackPending,
                emptyModelReadbackNeedsReconnect = if (verifiedProfileChanged) false else state.emptyModelReadbackNeedsReconnect,
                deviceEmptyRevision = null,
                selectedPlatformModel = model,
                selectedSensorProfile = profile,
                selectedLaserInstalled = model == PlatformModel.PLUS,
                deviceLaserInstalled = model == PlatformModel.PLUS,
                // A pre-GET snapshot can belong to the previous model.  Force the
                // post-GET runtime snapshot to establish laser truth for this config.
                deviceLaserAvailable = if (runtimeTruthMustBeReRead) null else state.deviceLaserAvailable,
                deviceProtectionDegraded = if (runtimeTruthMustBeReRead) null else state.deviceProtectionDegraded,
                showLaserFaultDialog = if (runtimeTruthMustBeReRead) false else state.showLaserFaultDialog,
                emptyDistance = EmptyDistanceState(),
                profileDistanceReady = false,
                profileDistanceFault = false,
                isDeviceConfigWritePending = false,
                deviceConfigStatus = if (recoveredWrite) {
                    "写入未确认；设备实际配置：${model.name}/${profile.name}"
                } else {
                    "设备已确认：${model.name}/${profile.name}"
                },
            )
        }
        appendSystemLog("[DEVICE_CONFIG] verified id=$identity model=$model profile=$profile generation=$generation epoch=$epoch")
        DemoAcceptanceDiagnostics.event(
            "DEVICE_CONFIG_VERIFIED",
            "model" to model.name,
            "profile" to profile.name,
            "generation" to generation,
            "epoch" to epoch,
        )
        activateProfileHistory(identity, profile, epoch)
        afterModelDiscovery(epoch, refreshRecords = refreshSensorRecord) {
            if (confirmedWrite || recoveredWrite) {
                // SET was independently confirmed by GET on this identity/epoch.
                // The GATT link remains valid; refresh runtime truth and restore
                // STREAM without hiding and rebuilding the whole page.
                scheduleProfileRuntimeRefreshTimeout(epoch)
                refreshRuntimeAfterProfileWrite()
            } else {
                sendCalibrationGetModel()
                enableDemoRealtimeStreamIfSupported(lastConnectionCapabilities)
                // The connection-time snapshot can arrive before DEVICE:GET_CONFIG.
                // Request a fresh runtime snapshot after the model is confirmed so Plus
                // laser faults are notified without requiring a reconnect.
                requestSnapshotRefresh()
            }
            if (model == PlatformModel.PLUS && profile != SensorProfile.NONE) sendEmptyDistanceGet()
        }
    }

    private fun handleProfileEmptyDistanceResult(event: Event.ProfileEmptyDistanceResult, epoch: Long) {
        if (profileEmptyReadFailedEpoch == epoch) return
        val state = _uiState.value
        val identity = state.deviceIdentity ?: return
        val profile = state.deviceSensorProfile ?: return
        val generation = state.deviceConfigGeneration ?: return
        if (!state.deviceConfigVerified || profile == SensorProfile.NONE || profileEpoch != epoch) return
        if (!event.success) {
            if (event.operation == "SET_CURRENT" || event.operation == "CLEAR") {
                profileEmptyTransaction.clear()
                emptyDistanceTimeoutJob?.cancel()
                // A storage-stage NACK can happen after the old model binding
                // was revoked. Without a revision in CAL_MODEL, do not restore
                // ready=1 on this link; a reconnect can re-read fresh truth.
                if (emptyModelRefreshEpoch == epoch) emptyModelInvalidatedEpoch = epoch
                _uiState.update {
                    calibrationSessionStore.markModelUnverifiedForEmptyMutation(it.copy(
                        emptyDistance = it.emptyDistance.copy(status = EmptyDistanceStatusUi.INVALID),
                        lastAckOrError = formatNackMessage(event.reason ?: "UNKNOWN"),
                    ))
                }
                appendSystemLog("[EMPTY_DISTANCE_UI] command_failed op=${event.operation} reason=${event.reason ?: "UNKNOWN"}")
                sendEmptyDistanceGet()
            } else if (event.operation == "GET") {
                profileEmptyReadFailedEpoch = epoch
                profileEmptyTransaction.clear()
                emptyDistanceTimeoutJob?.cancel()
                emptyModelReadbackTimeoutJob?.cancel()
                emptyModelReadbackTimeoutJob = null
                emptyModelInvalidatedEpoch = epoch
                pendingEmptyDistancePreviousConfirmedMm = null
                _uiState.update { calibrationSessionStore.markEmptyVerificationNeedsReconnect(it.copy(
                    emptyDistance = EmptyDistanceState(status = when {
                        state.maintenance.repairSupported && event.reason == "INVALID_EMPTY_RECORD" -> EmptyDistanceStatusUi.INVALID_RECORD
                        event.reason == "UNSUPPORTED" -> EmptyDistanceStatusUi.UNSUPPORTED
                        else -> EmptyDistanceStatusUi.READ_FAILED
                    }),
                    deviceEmptyRevision = null,
                    emptyDistanceControlSupported = event.supported ?: false,
                    lastAckOrError = formatNackMessage(event.reason ?: "UNKNOWN"),
                )) }
            }
            return
        }
        if (event.sensorProfile != profile || (!profileEmptyTransaction.isPending && event.generation != generation)) {
            // A rebuild may have committed a new generation before its ACK was lost.
            // Rediscover the profile first. Never adopt a generation from an unmatched EMPTY reply.
            if (state.maintenance.repairSupported && event.operation == "GET" && event.sensorProfile == profile &&
                (event.generation ?: 0L) > generation && !state.modelReadInProgress
            ) {
                beginModelDiscovery(epoch)
            }
            appendSystemLog("[EMPTY_DISTANCE_UI] ignored_wrong_profile_or_generation raw=${event.raw}")
            return
        }
        if (event.operation == "SET_CURRENT" || event.operation == "CLEAR") {
            if (profileEmptyTransaction.onCommandAck(event, identity, epoch)) {
                appendSystemLog("[EMPTY_DISTANCE_UI] command_accepted op=${event.operation} revision=${event.emptyRevision}; requesting GET")
                sendEmptyDistanceGet()
            } else {
                appendSystemLog("[EMPTY_DISTANCE_UI] ignored_unmatched_command_ack raw=${event.raw}")
            }
            return
        }
        if (event.operation != "GET") return
        var confirmedMutation = false
        if (profileEmptyTransaction.isPending) {
            if (profileEmptyTransaction.onGet(event, identity, epoch) == null) return
            confirmedMutation = true
            emptyDistanceTimeoutJob?.cancel()
            appendSystemLog("[EMPTY_DISTANCE_UI] write_readback_confirmed status=${event.status} revision=${event.emptyRevision}")
        } else if (state.deviceEmptyRevision != null && event.emptyRevision!! < state.deviceEmptyRevision) {
            return
        }
        val previous = pendingEmptyDistancePreviousConfirmedMm ?: state.emptyDistance.confirmedDistanceMm
        val nextEmpty = if (event.status == "SET") {
            calibrationSessionStore.markEmptyDistanceReadback(
                state = state,
                distanceMm = event.distanceMm,
                backend = when (profile) {
                    SensorProfile.J100_485 -> "LASER_485"
                    SensorProfile.CYD3S1612_IIC -> "CYD3S1612_IIC"
                    SensorProfile.NONE -> null
                },
                toleranceMm = event.toleranceMm,
                nowMs = System.currentTimeMillis(),
            ).emptyDistance
        } else EmptyDistanceState()
        val modelInvalidated = confirmedMutation ||
            (state.deviceEmptyRevision != null && event.emptyRevision != state.deviceEmptyRevision) ||
            (previous != null && previous != nextEmpty.confirmedDistanceMm)
        pendingEmptyDistancePreviousConfirmedMm = null
        if (modelInvalidated) emptyModelInvalidatedEpoch = epoch
        _uiState.update { current ->
            calibrationSessionStore.applyProfileEmptyReadback(
                state = current.copy(deviceConfigGeneration = event.generation),
                emptyDistance = nextEmpty,
                revision = event.emptyRevision!!,
                raw = event.raw,
                modelInvalidated = modelInvalidated,
            )
        }
        persistSessions()
        DemoAcceptanceDiagnostics.event("EMPTY_RECORD_VERIFIED", "epoch" to epoch,
            "generation" to event.generation, "revision" to event.emptyRevision, "status" to event.status)
        appendSystemLog("[EMPTY_DISTANCE_UI] verified id=$identity profile=$profile generation=${event.generation} revision=${event.emptyRevision} status=${event.status} distance_mm=${event.distanceMm ?: "-"}")
        if (modelInvalidated && emptyModelRefreshEpoch != epoch) {
            emptyModelRefreshEpoch = epoch
            emptyModelQuerySent = false
        }
        requestCalibrationModelAfterEmptyReadback(epoch)
    }

    fun dismissLaserFaultDialog() {
        DemoAcceptanceDiagnostics.event("LASER_FAULT_DIALOG_ACK")
        _uiState.update { it.copy(showLaserFaultDialog = false) }
    }

    fun sendCalibrationZero() {
        if (awaitingCalibrationZeroResult) {
            _uiState.update {
                it.copy(lastAckOrError = text(R.string.cal_zero_status_pending))
            }
            return
        }
        awaitingCalibrationZeroResult = true
        calibrationZeroTimeoutJob?.cancel()
        calibrationZeroTimeoutJob = viewModelScope.launch {
            delay(CALIBRATION_REQUEST_TIMEOUT_MS)
            if (!awaitingCalibrationZeroResult) return@launch
            awaitingCalibrationZeroResult = false
            appendSystemLog("[CAL_UI] calZero timeout after ${CALIBRATION_REQUEST_TIMEOUT_MS}ms")
            _uiState.update { it.copy(lastAckOrError = text(R.string.cal_zero_status_timeout)) }
        }
        appendSystemLog("[CAL_UI] calZeroRequested")
        viewModelScope.launch {
            runCatching {
                client.send(Command.CalibrationZero)
            }.onSuccess {
                _uiState.update { it.copy(lastAckOrError = text(R.string.message_sent, "CAL:ZERO")) }
            }.onFailure { error ->
                awaitingCalibrationZeroResult = false
                calibrationZeroTimeoutJob?.cancel()
                calibrationZeroTimeoutJob = null
                _uiState.update {
                    it.copy(
                        lastAckOrError = text(
                            R.string.message_send_failed,
                            "CAL:ZERO",
                            error.message ?: text(R.string.common_not_available),
                        ),
                    )
                }
            }
        }
    }

    fun startRecording() {
        if (_uiState.value.isRecording) return
        viewModelScope.launch(Dispatchers.IO) {
            recordingMutex.withLock {
                runCatching {
                    recorder.startSession()
                }.onSuccess { session ->
                    recordingSession = session
                    _uiState.update {
                        calibrationSessionStore.withCaptureAvailability(
                            it.copy(
                                isRecording = true,
                                recordingDestination = session.destinationLabel,
                                recordingStatus = text(R.string.recording_started, session.destinationLabel),
                            ),
                        )
                    }
                    appendSystemLog(text(R.string.log_recording_started, session.destinationLabel))
                    appendSystemLog("[CAL_UI] recording=true pointRecordEnabled=${_uiState.value.canCaptureCalibrationPoint}")
                }.onFailure { error ->
                    _uiState.update {
                        calibrationSessionStore.withCaptureAvailability(
                            it.copy(
                                isRecording = false,
                                recordingStatus = text(
                                    R.string.recording_failed,
                                    error.message ?: text(R.string.common_not_available),
                                ),
                            ),
                        )
                    }
                }
            }
        }
    }

    fun stopRecording() {
        stopRecordingIfActive(text(R.string.recording_stopped_manual))
    }

    fun clearCalibrationPoints() {
        val pointCount = _uiState.value.calibrationPoints.size
        if (pointCount <= 0) return

        _uiState.update { state ->
            calibrationSessionStore.reset(state)
        }
        persistSessions()
        appendSystemLog("[CAL_APP] points cleared count=$pointCount")
    }

    fun clearTestSession() {
        val clearResult = testSessionBridge.clearIfFinished(testSessionStore)
        val sessionId = clearResult.clearedSessionId ?: return
        testSessionStore = clearResult.session
        _uiState.update {
            it.copy(
                testSessionNotice = text(R.string.test_session_notice_cleared),
            )
        }
        publishTestSessionPanel(force = true)
        appendSystemLog("[TEST_SESSION] cleared id=$sessionId")
    }

    fun exportTestSession(request: TestSessionExportRequest) {
        val session = testSessionStore ?: return
        if (session.status != TestSessionStatusUi.FINISHED || session.samples.isEmpty()) {
            _uiState.update {
                it.copy(testSessionNotice = text(R.string.test_session_notice_export_unavailable))
            }
            publishTestSessionPanel(force = true)
            return
        }

        viewModelScope.launch(Dispatchers.IO) {
            runCatching {
                testSessionExporter.exportSession(session, request)
            }.onSuccess { result ->
                testSessionStore = testSessionBridge.markExported(
                    session = testSessionStore,
                    expectedSessionId = session.sessionId,
                    csvPath = result.csvDestinationLabel,
                    jsonPath = result.jsonDestinationLabel,
                )
                _uiState.update {
                    it.copy(
                        testSessionNotice = text(
                            R.string.test_session_notice_exported,
                            result.csvDestinationLabel,
                            result.jsonDestinationLabel,
                        ),
                    )
                }
                publishTestSessionPanel(force = true)
                appendSystemLog(
                    "[TEST_SESSION] export primary=${request.primaryLabel.name} secondary=${request.secondaryLabel.name}",
                )
                appendSystemLog(
                    "[TEST_SESSION] exported csv=${result.csvDestinationLabel} json=${result.jsonDestinationLabel}",
                )
            }.onFailure { error ->
                _uiState.update {
                    it.copy(
                        testSessionNotice = text(
                            R.string.test_session_notice_export_failed,
                            error.message ?: text(R.string.common_not_available),
                        ),
                    )
                }
                publishTestSessionPanel(force = true)
            }
        }
    }

    fun startMotionSampling() {
        val state = _uiState.value
        if (state.isMotionSamplingActive) return

        val now = System.currentTimeMillis()
        if (!state.isConnected || state.protocolMode != ProtocolMode.PRIMARY ||
            !state.deviceConfigVerified || !state.profileHistoryReady || profileHistoryOwner == null
        ) {
            _uiState.update { it.copy(motionSamplingStatus = text(R.string.motion_sampling_status_requires_primary_stream)) }
            appendSystemLog("[MOTION_SAMPLE] start rejected reason=PRIMARY_CONNECTION_REQUIRED")
            return
        }
        if (!state.notifyEnabled || !state.streamSubscriptionConfirmed || !state.profileDistanceReady ||
            lastStreamAtMs <= 0L || now - lastStreamAtMs > NO_STREAM_WARNING_TIMEOUT_MS
        ) {
            _uiState.update { it.copy(motionSamplingStatus = text(R.string.motion_sampling_status_requires_primary_stream)) }
            appendSystemLog("[MOTION_SAMPLE] start rejected reason=STREAM_NOT_READY lastStreamAtMs=$lastStreamAtMs")
            return
        }
        val sessionId = "motion_$now"
        val session = motionSamplingStore.start(
            state = state,
            metadata = MotionSamplingStartMetadata(
                sessionId = sessionId,
                startedAtMs = now,
                appVersion = appVersionName(),
            ),
        )
        motionSamplingSessionStore = session
        _uiState.update {
            it.copy(
                isMotionSamplingActive = true,
                motionSamplingSession = session,
                motionSamplingStatus = text(R.string.motion_sampling_status_started, sessionId),
            )
        }
        persistSessions()
        appendSystemLog("[MOTION_SAMPLE] session started id=$sessionId")
    }

    fun stopMotionSampling() {
        stopMotionSamplingIfActive(text(R.string.motion_sampling_status_stopped_manual))
    }

    fun clearMotionSamplingSession() {
        val state = _uiState.value
        val clearResult = motionSamplingStore.clear(
            session = motionSamplingSessionStore,
            isActive = state.isMotionSamplingActive,
        )
        val sessionId = clearResult.second ?: return
        motionSamplingSessionStore = clearResult.first
        _uiState.update {
            it.copy(
                motionSamplingSession = clearResult.first,
                motionSamplingStatus = text(R.string.motion_sampling_status_cleared),
            )
        }
        persistSessions()
        appendSystemLog("[MOTION_SAMPLE] session cleared id=$sessionId")
    }

    fun setMotionSamplingModeEnabled(enabled: Boolean) {
        val state = _uiState.value
        if (!state.isConnected || state.protocolMode != ProtocolMode.PRIMARY) return

        viewModelScope.launch {
            runCatching {
                client.send(Command.MotionSamplingModeSet(enabled))
            }.onSuccess {
                _uiState.update {
                    it.copy(
                        motionSamplingModeEnabled = enabled,
                        motionSamplingStatus = if (enabled) {
                            text(R.string.motion_sampling_status_mode_enabled)
                        } else {
                            text(R.string.motion_sampling_status_mode_disabled)
                        },
                        lastAckOrError = text(
                            R.string.message_sent,
                            if (enabled) {
                                text(R.string.action_enable_motion_sampling_mode)
                            } else {
                                text(R.string.action_disable_motion_sampling_mode)
                            },
                        ),
                    )
                }
                appendSystemLog("[MOTION_SAMPLE_MODE] enabled=$enabled")
            }.onFailure { error ->
                _uiState.update {
                    it.copy(
                        lastAckOrError = text(
                            R.string.message_send_failed,
                            if (enabled) {
                                text(R.string.action_enable_motion_sampling_mode)
                            } else {
                                text(R.string.action_disable_motion_sampling_mode)
                            },
                            error.message ?: text(R.string.common_not_available),
                        ),
                    )
                }
            }
        }
    }

    fun setFallStopProtectionEnabled(enabled: Boolean) {
        val state = _uiState.value
        if (!state.canEditProtectionControls()) return

        val epoch = client.currentConnectionEpoch ?: return
        val actionLabel = if (enabled) {
            text(R.string.action_enable_fall_stop_protection)
        } else {
            text(R.string.action_disable_fall_stop_protection)
        }

        _uiState.update {
            it.copy(
                isFallStopSyncInProgress = true,
                protectionWriteFeedback = null,
                fallStopAckConfirmed = false,
                fallStopCapabilityVerified = false,
            )
        }

        viewModelScope.launch {
            if (client.currentConnectionEpoch != epoch) return@launch
            runCatching {
                val ack = client.setFallStopProtectionAndAwaitAck(enabled, expectedEpoch = epoch)
                if (client.currentConnectionEpoch != epoch) return@launch
                _uiState.update {
                    it.copy(
                        fallStopEnabled = ack.enabled,
                        fallStopStateKnown = true,
                        fallStopAckConfirmed = true,
                        fallStopCapabilityVerified = false,
                        protocolMode = mergeProtocolMode(
                            currentMode = it.protocolMode,
                            observedMode = ProtocolMode.PRIMARY,
                        ),
                        lastAckOrError = ack.raw,
                    )
                }
                appendSystemLog(
                    "[FALL_STOP_UI] ack enabled=${ack.enabled} mode=${ack.mode ?: "UNKNOWN"}",
                )
                val probe = runCatching { client.capabilityProbe(expectedEpoch = epoch) }.getOrNull()
                ack to probe
            }.onSuccess { (ack, probe) ->
                if (client.currentConnectionEpoch != epoch) return@onSuccess
                val actualEnabled = probe?.capabilities?.let(::isFallStopEnabled)
                if (probe?.mode == ProtocolMode.PRIMARY && actualEnabled != null) {
                    val feedback = if (actualEnabled == enabled) text(R.string.message_sent, actionLabel)
                        else text(R.string.protection_switch_readback_mismatch)
                    _uiState.update {
                        it.copy(
                            fallStopEnabled = actualEnabled,
                            fallStopStateKnown = true,
                            fallStopAckConfirmed = false,
                            fallStopCapabilityVerified = true,
                            isFallStopSyncInProgress = false,
                            capabilityInfo = probe.capabilities?.let(::formatCapabilities) ?: it.capabilityInfo,
                            protocolMode = probe.mode,
                            lastAckOrError = feedback,
                            protectionWriteFeedback = feedback,
                        )
                    }
                    appendSystemLog(
                        "[FALL_STOP_UI] requested=$enabled applied=$actualEnabled mode=${probe.mode.name}",
                    )
                    return@onSuccess
                }

                val feedback = text(
                    R.string.message_sent_with_partial_confirmation,
                    actionLabel,
                )
                _uiState.update {
                    it.copy(
                        fallStopEnabled = ack.enabled,
                        fallStopStateKnown = true,
                        fallStopAckConfirmed = true,
                        fallStopCapabilityVerified = false,
                        isFallStopSyncInProgress = false,
                        capabilityInfo = probe?.capabilities?.let(::formatCapabilities) ?: it.capabilityInfo,
                        protocolMode = mergeProtocolMode(
                            currentMode = it.protocolMode,
                            observedMode = probe?.mode ?: ProtocolMode.PRIMARY,
                        ),
                        lastAckOrError = feedback,
                        protectionWriteFeedback = feedback,
                    )
                }
                appendSystemLog(
                    "[FALL_STOP_UI] ack_confirmed requested=$enabled applied=${ack.enabled} capability_verify=unavailable mode=${probe?.mode?.name ?: "PRIMARY"} reason=${probe?.reason ?: "UNKNOWN"}",
                )
            }.onFailure { error ->
                if (error is CancellationException && error !is TimeoutCancellationException) throw error
                if (client.currentConnectionEpoch != epoch) return@onFailure
                val feedback = text(
                    R.string.message_send_failed,
                    actionLabel,
                    error.message ?: text(R.string.common_not_available),
                )
                _uiState.update {
                    it.copy(
                        isFallStopSyncInProgress = false,
                        fallStopAckConfirmed = false,
                        fallStopCapabilityVerified = false,
                        lastAckOrError = feedback,
                        protectionWriteFeedback = feedback,
                    )
                }
            }
        }
    }

    fun setLeaveProtectionEnabled(enabled: Boolean) {
        val state = _uiState.value
        if (!state.canEditProtectionControls() || !state.leaveProtectionSupported) return

        val epoch = client.currentConnectionEpoch ?: return
        val actionLabel = if (enabled) {
            text(R.string.action_enable_leave_protection)
        } else {
            text(R.string.action_disable_leave_protection)
        }

        _uiState.update {
            it.copy(
                isLeaveProtectionSyncInProgress = true,
                protectionWriteFeedback = null,
                leaveProtectionAckConfirmed = false,
                leaveProtectionCapabilityVerified = false,
            )
        }

        viewModelScope.launch {
            if (client.currentConnectionEpoch != epoch) return@launch
            runCatching {
                val ack = client.setLeaveProtectionAndAwaitAck(enabled, expectedEpoch = epoch)
                if (client.currentConnectionEpoch != epoch) return@launch
                _uiState.update {
                    it.copy(
                        leaveProtectionEnabled = ack.enabled,
                        leaveProtectionSupported = ack.supported,
                        leaveProtectionStateKnown = true,
                        leaveProtectionAckConfirmed = true,
                        leaveProtectionCapabilityVerified = false,
                        protocolMode = mergeProtocolMode(
                            currentMode = it.protocolMode,
                            observedMode = ProtocolMode.PRIMARY,
                        ),
                        lastAckOrError = ack.raw,
                    )
                }
                appendSystemLog(
                    "[LEAVE_PROTECTION_UI] ack enabled=${ack.enabled} supported=${ack.supported} effect=${ack.effect ?: "UNKNOWN"}",
                )
                val probe = runCatching { client.capabilityProbe(expectedEpoch = epoch) }.getOrNull()
                ack to probe
            }.onSuccess { (ack, probe) ->
                if (client.currentConnectionEpoch != epoch) return@onSuccess
                val probeCapabilities = probe?.capabilities
                val actualEnabled = probeCapabilities?.let(::isLeaveProtectionEnabled)
                if (probe?.mode == ProtocolMode.PRIMARY && actualEnabled != null) {
                    val feedback = if (actualEnabled == enabled) text(R.string.message_sent, actionLabel)
                        else text(R.string.protection_switch_readback_mismatch)
                    _uiState.update {
                        it.copy(
                            leaveProtectionEnabled = actualEnabled,
                            leaveProtectionSupported = isLeaveProtectionSupported(probeCapabilities)
                                ?: it.leaveProtectionSupported,
                            leaveProtectionStateKnown = true,
                            leaveProtectionAckConfirmed = false,
                            leaveProtectionCapabilityVerified = true,
                            isLeaveProtectionSyncInProgress = false,
                            capabilityInfo = formatCapabilities(probeCapabilities),
                            protocolMode = probe.mode,
                            lastAckOrError = feedback,
                            protectionWriteFeedback = feedback,
                        )
                    }
                    appendSystemLog(
                        "[LEAVE_PROTECTION_UI] requested=$enabled applied=$actualEnabled mode=${probe.mode.name}",
                    )
                    return@onSuccess
                }

                val feedback = text(
                    R.string.message_sent_with_partial_confirmation,
                    actionLabel,
                )
                _uiState.update {
                    it.copy(
                        leaveProtectionEnabled = ack.enabled,
                        leaveProtectionSupported = ack.supported,
                        leaveProtectionStateKnown = true,
                        leaveProtectionAckConfirmed = true,
                        leaveProtectionCapabilityVerified = false,
                        isLeaveProtectionSyncInProgress = false,
                        capabilityInfo = probe?.capabilities?.let(::formatCapabilities) ?: it.capabilityInfo,
                        protocolMode = mergeProtocolMode(
                            currentMode = it.protocolMode,
                            observedMode = probe?.mode ?: ProtocolMode.PRIMARY,
                        ),
                        lastAckOrError = feedback,
                        protectionWriteFeedback = feedback,
                    )
                }
                appendSystemLog(
                    "[LEAVE_PROTECTION_UI] ack_confirmed requested=$enabled applied=${ack.enabled} supported=${ack.supported} capability_verify=unavailable effect=${ack.effect ?: "UNKNOWN"} mode=${probe?.mode?.name ?: "PRIMARY"} reason=${probe?.reason ?: "UNKNOWN"}",
                )
            }.onFailure { error ->
                if (error is CancellationException && error !is TimeoutCancellationException) throw error
                if (client.currentConnectionEpoch != epoch) return@onFailure
                val feedback = text(
                    R.string.message_send_failed,
                    actionLabel,
                    error.message ?: text(R.string.common_not_available),
                )
                _uiState.update {
                    it.copy(
                        isLeaveProtectionSyncInProgress = false,
                        leaveProtectionAckConfirmed = false,
                        leaveProtectionCapabilityVerified = false,
                        lastAckOrError = feedback,
                        protectionWriteFeedback = feedback,
                    )
                }
            }
        }
    }

    fun exportMotionSamplingSession(request: MotionSamplingExportRequest) {
        val state = _uiState.value
        val session = motionSamplingSessionStore ?: return
        if (state.isMotionSamplingActive || session.rows.isEmpty()) return

        viewModelScope.launch(Dispatchers.IO) {
            runCatching {
                motionSamplingExporter.exportSession(session, request)
            }.onSuccess { result ->
                motionSamplingSessionStore = motionSamplingStore.markExported(
                    session = motionSamplingSessionStore,
                    expectedSessionId = session.sessionId,
                    request = request,
                    csvDestinationLabel = result.csvDestinationLabel,
                    jsonDestinationLabel = result.jsonDestinationLabel,
                )
                _uiState.update {
                    it.copy(
                        motionSamplingSession = motionSamplingSessionStore,
                        motionSamplingStatus = text(R.string.motion_sampling_status_exported, result.csvDestinationLabel),
                    )
                }
                appendSystemLog(
                    "[MOTION_SAMPLE] export primary=${request.primaryLabel.name} sub=${request.subLabel.name} filename=${result.csvFileName}",
                )
                appendSystemLog(
                    "[MOTION_SAMPLE] metadata waveFrequencyHz=${session.waveFrequencyHz ?: -1} waveIntensity=${session.waveIntensity ?: -1}",
                )
                appendSystemLog(
                    "[MOTION_SAMPLE] export csv=${result.csvDestinationLabel} json=${result.jsonDestinationLabel ?: "-"}",
                )
            }.onFailure { error ->
                _uiState.update {
                    it.copy(
                        motionSamplingStatus = text(
                            R.string.motion_sampling_status_export_failed,
                            error.message ?: text(R.string.common_not_available),
                        ),
                    )
                }
            }
        }
    }

    fun clearRawLog() {
        resetRawConsoleState()
        _uiState.update { it.copy(rawLogLines = emptyList()) }
    }

    private fun observeClient() {
        viewModelScope.launch {
            client.scanResults.collect { devices ->
                val filtered = devices
                    .filter(::isPreferredDevice)
                    .sortedWith(
                        compareByDescending<BleScanResult> { it.advertisesUartService }
                            .thenByDescending { it.rssi },
                    )

                _uiState.update { state ->
                    val activeScan = isScanActive(state.scanState)
                    val nextScanState = when {
                        !activeScan -> ScanState.Idle
                        filtered.isNotEmpty() -> ScanState.Results(filtered.size)
                        else -> ScanState.Scanning
                    }
                    state.copy(scanResults = filtered, scanState = nextScanState)
                }
            }
        }

        viewModelScope.launch {
            client.connection.collect { connection ->
                val transportDrop = hadConnectedSession &&
                    !disconnectRequested &&
                    (connection is ConnectionState.Disconnected || connection is ConnectionState.Error)
                if (transportDrop) {
                    val detail = (connection as? ConnectionState.Error)?.message
                        ?: text(R.string.connection_state_disconnected)
                    val safetyStatus = transportDisconnectSafetyStatus(detail)
                    finishTestSessionIfRecording(
                        result = "ABNORMAL_STOP",
                        stopReason = "BLE_DISCONNECTED",
                        stopSource = "FORMAL_SAFETY_OTHER",
                    )
                    appendSystemLog(text(R.string.log_transport_disconnect_safety, detail))
                    _uiState.update { current ->
                        calibrationSessionStore.withCaptureAvailability(
                            current.copy(
                                safetyStatus = safetyStatus,
                                faultStatus = faultStatusFromCode(safetyStatus.code),
                                lastAckOrError = formatSafetyStatusMessage(safetyStatus),
                                stableWeight = null,
                                stableWeightActive = false,
                                testSessionNotice = text(R.string.test_session_notice_stopped_disconnect),
                            ),
                        )
                    }
                    publishTestSessionPanel(force = true)
                }

                _uiState.update { state ->
                    val isConnected = connection is ConnectionState.Connected
                    val isConnecting = when (connection) {
                        ConnectionState.Connecting,
                        ConnectionState.DiscoveringServices,
                        ConnectionState.Subscribing,
                        -> true

                        else -> false
                    }

                    val errorMessage = if (connection is ConnectionState.Error) {
                        connection.message
                    } else {
                        null
                    }

                    val notifyEnabled = connection is ConnectionState.Connected
                    val notifyError = when {
                        connection is ConnectionState.Connected -> null
                        connection is ConnectionState.Error -> connection.message
                        connection is ConnectionState.Disconnected -> null
                        else -> state.notifyError
                    }

                    calibrationSessionStore.withCaptureAvailability(
                        state.copy(
                            connectionState = connection,
                            isConnected = isConnected,
                            isConnecting = isConnecting,
                            connectedDeviceName = if (isConnected) {
                                state.connectedDeviceName ?: selectedDeviceName
                            } else if (state.isDeviceSheetVisible || isConnecting) {
                                state.connectedDeviceName
                            } else {
                                null
                            },
                            statusLabel = currentStatusLabel(connectionState = connection, isScanning = isScanActive(state.scanState)),
                            notifyEnabled = notifyEnabled,
                            notifyError = notifyError,
                            lastAckOrError = errorMessage ?: state.lastAckOrError,
                        ),
                    )
                }

                if (connection is ConnectionState.Connected) {
                    hadConnectedSession = true
                    disconnectRequested = false
                }

                if (connection is ConnectionState.Error) {
                    appendSystemLog(
                        text(
                            R.string.log_notify_failed,
                            connection.message,
                        ),
                    )
                }
                if (connection is ConnectionState.Error || connection is ConnectionState.Disconnected) {
                    profileStreamSubscriptionGate.retire()
                    profileRecoveryReadPending = false
                    profileSnapshotRefreshGate.retire()
                    stopMotionSamplingIfActive(text(R.string.motion_sampling_status_stopped_disconnect))
                    flushPendingProfileHistory()?.let { profileHistoryFlushJob = it }
                    profileHistoryOwner = null
                    profileHistoryLoadJob?.cancel()
                    profileConfigTransaction.clear()
                    profileEmptyTransaction.clear()
                    profileConfigTimeoutJob?.cancel()
                    profileDistanceExpiryJob?.cancel()
                    profileObservedSequence = null
                    profileDistanceLastAcceptedAtMs = 0L
                    consecutiveProfileSamples = 0
                    profileEpoch = null
                    verifiedEmptyRead?.cancel()
                    maintenanceJob?.cancel()
                    maintenanceEpoch = null
                    modelDiscovery.retire()
                    lastConnectionCapabilities = null
                    profileEmptyReadFailedEpoch = null
                    emptyModelRefreshEpoch = null
                    emptyModelQuerySent = false
                    emptyModelInvalidatedEpoch = null
                    emptyModelReadbackTimeoutJob?.cancel()
                    emptyModelReadbackTimeoutJob = null
                    hadConnectedSession = false
                    pendingCapture = null
                    awaitingCalibrationZeroResult = false
                    awaitingModelWriteResult = false
                    awaitingModelReadback = false
                    legacyModelWriteJob?.cancel()
                    pendingWriteModelType = null
                    pendingModelReadback = null
                    wavePendingLifecycleStore.clearAll()
                    lastRequestedWaveParams = null
                    liveWaveParamSendJob?.cancel()
                    waveTruthRefreshJob?.cancel()
                    if (disconnectRequested) {
                        disconnectRequested = false
                    }
                    streamWatchdogJob?.cancel()
                    measurementTrace.reset()
                    clearStableBaseline()
                    stopRecordingIfActive(text(R.string.recording_stopped_disconnect))
                    stopMotionSamplingIfActive(text(R.string.motion_sampling_status_stopped_disconnect))
                    resetMeasurementDisplayState()
                    resetSessionStores(clearTestSession = false, clearMotionSamplingSession = true)
                    motionSamplingSessionStore = null
                    _uiState.update { state ->
                        calibrationSessionStore.withCaptureAvailability(
                                state.copy(
                                    devicePlatformModel = null,
                                    maintenance = ModelMaintenanceState(),
                                    modelReadInProgress = false,
                                    modelWriteError = null,
                                    modelSelectionMade = false,
                                    deviceIdentity = null,
                                    deviceSensorProfile = null,
                                    deviceConfigGeneration = null,
                                    deviceConfigVerified = false,
                                    legacyModelConfirmed = false,
                                    confirmedPlatformModel = null,
                                    modelReadRetryAvailable = false,
                                    profileRuntimeRefreshPending = false,
                                    emptyModelReadbackPending = false,
                                    emptyModelReadbackNeedsReconnect = false,
                                    profileHistoryReady = false,
                                    deviceEmptyRevision = null,
                                    selectedSensorProfile = SensorProfile.NONE,
                                    profileDistanceReady = false,
                                    profileDistanceFault = false,
                                    streamSubscriptionConfirmed = false,
                                    selectedPlatformModel = PlatformModel.BASE,
                                    selectedLaserInstalled = false,
                                    deviceLaserInstalled = null,
                                    deviceLaserAvailable = null,
                                    deviceProtectionDegraded = null,
                                    deviceDegradedStartAvailable = null,
                                    deviceDegradedStartEnabled = null,
                                    deviceRuntimeReady = null,
                                    deviceStartReady = null,
                                    deviceBaselineReady = null,
                                    deviceReasonCode = "NONE",
                                    deviceSafetyEffectCode = "NONE",
                                    isRecording = false,
                                    recordingDestination = null,
                                    recordingStatus = text(R.string.recording_stopped_disconnect),
                                    waveOutputActive = false,
                                    isWaveStartPending = false,
                                    isWaveStopPending = false,
                                    captureStatus = null,
                                    writeModelStatus = null,
                                    emptyDistance = EmptyDistanceState(),
                                    calibrationPoints = emptyList(),
                                    latestCalibrationPoint = null,
                                    preparedModel = null,
                                    comparisonResult = null,
                                    motionSamplingSession = null,
                                    emptyDistanceControlSupported = null,
                                    weightModel = WeightModelState(),
                                    weightModelClearSupported = null,
                                    deviceConfigStatus = null,
                                    isDeviceConfigWritePending = false,
                                    protectionWriteFeedback = null,
                                    fallStopEnabled = true,
                                    fallStopStateKnown = false,
                                    fallStopAckConfirmed = false,
                                    fallStopCapabilityVerified = false,
                                    isFallStopSyncInProgress = false,
                                    leaveProtectionEnabled = true,
                                    leaveProtectionSupported = false,
                                    leaveProtectionStateKnown = false,
                                    leaveProtectionAckConfirmed = false,
                                    leaveProtectionCapabilityVerified = false,
                                    isLeaveProtectionSyncInProgress = false,
                                ),
                            ).resetWaveRuntime()
                    }
                    publishTestSessionPanel(force = true)
                }
            }
        }

        viewModelScope.launch {
            client.rawLinesWithEpoch.collect { incoming ->
                if (incoming.epoch != client.currentConnectionEpoch) return@collect
                handleSessionLogLine(incoming.line)
                if (shouldAppendIncomingRawLine(incoming.line)) {
                    appendRawLog("RX", incoming.line)
                }
            }
        }

        viewModelScope.launch {
            client.rawChunks.collect { chunk ->
                if (_uiState.value.verboseStreamLogsEnabled) {
                    appendRawLog("RX-RAW", chunk)
                }
            }
        }

        viewModelScope.launch {
            client.transportLogs.collect { line ->
                appendRawLog("SYS", line)
            }
        }

        viewModelScope.launch {
            client.outgoingLines.collect { line ->
                appendRawLog("TX", line)
            }
        }

        viewModelScope.launch {
            client.eventsWithEpoch.collect { stamped ->
                if (stamped.epoch != client.currentConnectionEpoch) return@collect
                val event = stamped.event
                // The tracked SDK request owns maintenance replies, including unsupported-command NACKs.
                if ((event is Event.Nack || event is Event.Error) && stamped.lastWrite?.line?.let { line ->
                        when (line) {
                            "DEVICE:INFO?", "DEVICE:SECURITY?", "DEVICE:MODEL?", "DEVICE:RESET_MODEL" -> true
                            "EMPTY:GET", "EMPTY:SET_CURRENT", "EMPTY:CLEAR" -> _uiState.value.maintenance.repairSupported
                            else -> line.startsWith("DEVICE:SET_MODEL ")
                        }
                    } == true
                ) return@collect
                when (event) {
                    is Event.DeviceInfo, is Event.DeviceSecurity, is Event.ModelRecords, is Event.ModelWriteAck -> Unit
                    is Event.DeviceIdentity -> handleDeviceIdentity(event, stamped.epoch, stamped.lastWrite)
                    is Event.ProfileConfigResult -> handleProfileConfigResult(event, stamped.epoch, stamped.lastWrite)
                    is Event.ProfileEmptyDistanceResult -> {
                        if (!_uiState.value.maintenance.repairSupported) handleProfileEmptyDistanceResult(event, stamped.epoch)
                    }
                    is Event.StreamSample -> {
                        if (_uiState.value.deviceConfigVerified &&
                            _uiState.value.streamSubscriptionConfirmed &&
                            !profileConfigTransaction.isPending &&
                            sampleMatchesVerifiedProfile(event)
                        ) {
                            onStreamSample(event, stamped.epoch)
                        } else if (_uiState.value.deviceConfigVerified) {
                            consecutiveProfileSamples = 0
                            _uiState.update { it.copy(profileDistanceReady = false) }
                        }
                    }

                    is Event.BaselineMain -> {
                        sessionCaptureSignals = sessionCaptureSignals.copy(
                            baselineReady = event.baselineReady,
                            stableWeight = event.stableWeightKg,
                            mainMa12 = event.ma12WeightKg,
                            deviation = event.deviationKg,
                            ratio = event.ratio,
                            mainState = event.mainState,
                            abnormalDurationMs = event.abnormalDurationMs,
                            dangerDurationMs = event.dangerDurationMs,
                            stopReason = event.stopReason,
                            stopSource = event.stopSource,
                        )
                        _uiState.update {
                            it.copy(
                                deviceStartReady = event.startReady ?: it.deviceStartReady,
                                deviceBaselineReady = event.baselineReady,
                                stableWeight = event.stableWeightKg ?: it.stableWeight,
                                stableWeightActive = event.baselineReady,
                            ).syncWaveControlFlags()
                        }
                    }

                    is Event.Stop -> {
                        sessionCaptureSignals = sessionCaptureSignals.copy(
                            stopReason = event.stopReason,
                            stopSource = event.stopSource,
                        )
                        wavePendingLifecycleStore.ensureStopRequestIf(_uiState.value.waveOutputActive)
                        cancelPendingWaveStart(
                            "EVT_STOP:${event.stopReason}:${event.stopSource}:${event.effect.name}:${event.state.name}",
                        )
                        stagePendingWaveStopCompletion(
                            result = when {
                                event.stopSource == "USER_MANUAL_OTHER" -> "NORMAL_STOP"
                                event.effect == SafetyEffect.ABNORMAL_STOP -> "ABNORMAL_STOP"
                                else -> "AUTO_STOP"
                            },
                            stopReason = event.stopReason,
                            stopSource = event.stopSource,
                        )
                        schedulePendingWaveTruthRefresh("EVT_STOP")
                        _uiState.update {
                            it.applyWaveOutputTransition(false)
                                .syncFormalWaveTruth()
                                .syncWaveControlFlags()
                        }
                        reconcileTestSessionWithFormalWaveTruth(
                            source = "EVT_STOP",
                            waveOutputActive = _uiState.value.waveOutputActive,
                        )
                    }

                    is Event.Stable -> _uiState.update {
                        it.copy(
                            stableWeight = event.stableWeightKg,
                            stableWeightActive = true,
                        )
                    }

                    is Event.Param -> _uiState.update {
                        it.copy(
                            calibrationZero = event.zeroDistance,
                            calibrationFactor = event.scaleFactor,
                        )
                    }

                    is Event.State -> _uiState.update {
                        val nextState = event.state
                        val nextSafetyStatus = if (
                            nextState == DeviceState.RUNNING &&
                            it.safetyStatus.effectCode == SafetyEffect.RECOVERABLE_PAUSE.name
                        ) {
                            defaultSafetyStatus()
                        } else {
                            it.safetyStatus
                        }
                        it.applyWaveOutputTransition(
                            resolveAuthoritativeWaveOutput(
                                currentWaveOutputActive = it.waveOutputActive,
                                authoritativeTopState = nextState,
                                authoritativeWaveOutputActive = null,
                            ),
                        ).copy(
                            deviceState = nextState,
                            safetyStatus = nextSafetyStatus,
                        ).syncFormalWaveTruth().syncWaveControlFlags()
                    }.also {
                        if (event.state == DeviceState.IDLE || event.state == DeviceState.FAULT_STOP) {
                            cancelPendingWaveStart("EVT_STATE_${event.state.name}")
                            if (!wavePendingLifecycleStore.hasPendingStopCompletion &&
                                testSessionStore?.status == TestSessionStatusUi.RECORDING
                            ) {
                                stagePendingWaveStopCompletion(
                                    result = if (event.state == DeviceState.FAULT_STOP) {
                                        "ABNORMAL_STOP"
                                    } else {
                                        "AUTO_STOP"
                                    },
                                    stopReason = event.state.name,
                                    stopSource = sessionCaptureSignals.stopSource,
                                )
                            }
                            if (!_uiState.value.waveOutputActive) {
                                confirmPendingWaveStop("EVT_STATE_${event.state.name}")
                            }
                        }
                    }

                    is Event.Fault -> {
                        val faultStatus = faultStatusFromCode(event.code)
                        cancelPendingWaveStart("EVT_FAULT:${faultStatus.codeName}")
                        _uiState.update {
                            val clearsStableBaseline = shouldClearStableBaseline(
                                reasonCode = faultStatus.codeName,
                                code = faultStatus.code,
                            )
                            val measurementUnavailable = faultStatus.codeName == "MEASUREMENT_UNAVAILABLE"
                            it.copy(
                                faultStatus = faultStatus,
                                deviceReasonCode = faultStatus.codeName,
                                deviceDegradedStartAvailable = if (measurementUnavailable &&
                                    it.devicePlatformModel == PlatformModel.PLUS
                                ) {
                                    true
                                } else {
                                    false
                                },
                                deviceDegradedStartEnabled = if (measurementUnavailable) {
                                    it.deviceDegradedStartEnabled
                                } else {
                                    false
                                },
                                lastAckOrError = text(R.string.message_fault, faultStatus.label),
                                stableWeight = if (clearsStableBaseline) null else it.stableWeight,
                                stableWeightActive = if (clearsStableBaseline) false else it.stableWeightActive,
                            ).syncFormalWaveTruth().syncWaveControlFlags()
                        }
                        wavePendingLifecycleStore.ensureStopRequestIf(
                            _uiState.value.waveOutputActive ||
                                testSessionStore?.status == TestSessionStatusUi.RECORDING,
                        )
                        stagePendingWaveStopCompletion(
                            result = if (faultStatus.codeName == "USER_LEFT_PLATFORM") {
                                "AUTO_STOP"
                            } else {
                                "ABNORMAL_STOP"
                            },
                            stopReason = faultStatus.codeName,
                            stopSource = sessionCaptureSignals.stopSource,
                        )
                        schedulePendingWaveTruthRefresh("EVT_FAULT")
                    }

                    is Event.Safety -> {
                        val authoritativeWaveStopped = shouldTreatSafetyAsWaveStopped(event)
                        val safetyStatus = safetyStatusFromEvent(event)
                        _uiState.update {
                            val nextState = if (event.state != DeviceState.UNKNOWN) {
                                event.state
                            } else {
                                it.deviceState
                            }
                            val clearsStableBaseline = shouldClearStableBaseline(
                                reasonCode = safetyStatus.reasonCode,
                                code = safetyStatus.code,
                            )
                            val measurementUnavailable = safetyStatus.reasonCode == "MEASUREMENT_UNAVAILABLE"
                            it.applyWaveOutputTransition(
                                if (authoritativeWaveStopped) false else it.waveOutputActive,
                            ).copy(
                                deviceState = nextState,
                                faultStatus = event.code?.let(::faultStatusFromCode) ?: it.faultStatus,
                                deviceReasonCode = safetyStatus.reasonCode,
                                deviceSafetyEffectCode = safetyStatus.effectCode,
                                deviceDegradedStartAvailable = if (measurementUnavailable &&
                                    it.devicePlatformModel == PlatformModel.PLUS
                                ) {
                                    true
                                } else {
                                    false
                                },
                                deviceDegradedStartEnabled = if (measurementUnavailable) {
                                    it.deviceDegradedStartEnabled
                                } else {
                                    false
                                },
                                safetyStatus = safetyStatus,
                                lastAckOrError = formatSafetyStatusMessage(safetyStatus),
                                stableWeight = if (clearsStableBaseline) null else it.stableWeight,
                                stableWeightActive = if (clearsStableBaseline) false else it.stableWeightActive,
                            ).syncFormalWaveTruth().syncWaveControlFlags()
                        }
                        if (
                            event.effect == SafetyEffect.ABNORMAL_STOP ||
                            event.effect == SafetyEffect.RECOVERABLE_PAUSE ||
                            event.wave.name == "STOPPED" ||
                            event.state == DeviceState.FAULT_STOP ||
                            event.state == DeviceState.IDLE
                        ) {
                            cancelPendingWaveStart(
                                "EVT_SAFETY:${event.reason}:${event.effect.name}:${event.state.name}:${event.wave.name}",
                            )
                            wavePendingLifecycleStore.ensureStopRequestIf(
                                _uiState.value.waveOutputActive ||
                                    testSessionStore?.status == TestSessionStatusUi.RECORDING,
                            )
                            stagePendingWaveStopCompletion(
                                result = when (event.effect) {
                                    SafetyEffect.ABNORMAL_STOP -> "ABNORMAL_STOP"
                                    SafetyEffect.RECOVERABLE_PAUSE -> "AUTO_STOP"
                                    else -> "AUTO_STOP"
                                },
                                stopReason = event.reason,
                                stopSource = sessionCaptureSignals.stopSource,
                            )
                            schedulePendingWaveTruthRefresh("EVT_SAFETY")
                        }
                        if (authoritativeWaveStopped) {
                            reconcileTestSessionWithFormalWaveTruth(
                                source = "EVT_SAFETY_AUTHORITATIVE_INACTIVE",
                                waveOutputActive = _uiState.value.waveOutputActive,
                            )
                        }
                    }

                    is Event.Snapshot -> {
                        if (profileSnapshotRefreshGate.predatesConfirmedSnapshot(stamped.epoch, stamped.lastWrite)) return@collect
                        val previousLaserFaultDialogVisible = _uiState.value.showLaserFaultDialog
                        val postWriteSnapshot = profileSnapshotRefreshGate.acceptSnapshot(stamped.epoch, stamped.lastWrite)
                        _uiState.update {
                            // During a profile SET/GET transaction, snapshots already in
                            // flight can still describe the previous reader.  Do not let
                            // them overwrite runtime truth until the explicitly requested
                            // post-write snapshot crosses the refresh gate.
                            val runtimeSnapshotAccepted = (!it.profileRuntimeRefreshPending || postWriteSnapshot) &&
                                !(it.legacyModelConfirmed && it.isDeviceConfigWritePending)
                            val nextDeviceState = if (runtimeSnapshotAccepted && event.topState != DeviceState.UNKNOWN) {
                                event.topState
                            } else {
                                it.deviceState
                            }
                            val startReadyMergeContext = currentSnapshotStartReadyMergeContext()
                            val nextWaveOutputActive = resolveAuthoritativeWaveOutput(
                                currentWaveOutputActive = it.waveOutputActive,
                                authoritativeTopState = nextDeviceState,
                                authoritativeWaveOutputActive = if (runtimeSnapshotAccepted) {
                                    event.waveOutputActive
                                } else {
                                    null
                                },
                            )
                            val snapshotLeaveStopEnabled = if (runtimeSnapshotAccepted) {
                                event.leaveStopEnabled
                            } else {
                                null
                            }
                            // DEVICE:GET_CONFIG is the model owner.  A SNAPSHOT may use
                            // its model only during the explicit post-write refresh; a
                            // queued snapshot from before SET must not change the page.
                            val confirmedModel = when {
                                runtimeSnapshotAccepted && !it.isDeviceConfigWritePending -> it.confirmedPlatformModel
                                postWriteSnapshot -> event.platformModel ?: it.devicePlatformModel
                                else -> null
                            }
                            val shouldShowLaserFault = shouldNotifyPlusLaserUnavailable(
                                previousModel = it.devicePlatformModel,
                                previousLaserAvailable = it.deviceLaserAvailable,
                                nextModel = confirmedModel,
                                nextLaserAvailable = if (runtimeSnapshotAccepted) event.laserAvailable else null,
                            )
                            val nextReasonCode = if (!runtimeSnapshotAccepted) {
                                it.deviceReasonCode
                            } else {
                                event.currentReasonCode
                                    ?: if (confirmedModel == PlatformModel.PLUS && event.laserAvailable == false) {
                                        "MEASUREMENT_UNAVAILABLE"
                                    } else {
                                        it.deviceReasonCode
                                    }
                            }
                            val nextSafetyEffectCode = if (runtimeSnapshotAccepted) {
                                event.currentSafetyEffect ?: it.deviceSafetyEffectCode
                            } else {
                                it.deviceSafetyEffectCode
                            }
                            it.applyWaveOutputTransition(nextWaveOutputActive).copy(
                                protocolMode = mergeProtocolMode(
                                    currentMode = it.protocolMode,
                                    observedMode = ProtocolMode.PRIMARY,
                                ),
                                deviceState = nextDeviceState,
                                // Formal DEVICE:GET_CONFIG owns the confirmed model.
                                // A queued pre-switch SNAPSHOT must not replace it.
                                devicePlatformModel = if (it.confirmedPlatformModel != null || it.isDeviceConfigWritePending) it.devicePlatformModel
                                    else event.platformModel ?: it.devicePlatformModel,
                                deviceLaserInstalled = if (it.confirmedPlatformModel != null || it.isDeviceConfigWritePending) it.deviceLaserInstalled
                                    else event.laserInstalled ?: it.deviceLaserInstalled,
                                deviceLaserAvailable = if (runtimeSnapshotAccepted) event.laserAvailable else it.deviceLaserAvailable,
                                deviceProtectionDegraded = if (runtimeSnapshotAccepted) event.protectionDegraded else it.deviceProtectionDegraded,
                                deviceDegradedStartAvailable = if (runtimeSnapshotAccepted) event.degradedStartAvailable else it.deviceDegradedStartAvailable,
                                deviceDegradedStartEnabled = if (runtimeSnapshotAccepted) event.degradedStartEnabled else it.deviceDegradedStartEnabled,
                                // Notification only; it never grants or changes start
                                // permission.  The edge helper prevents every snapshot
                                // from reopening the same acknowledged notice.
                                showLaserFaultDialog = it.showLaserFaultDialog || shouldShowLaserFault,
                                deviceRuntimeReady = if (runtimeSnapshotAccepted) event.runtimeReady else it.deviceRuntimeReady,
                                deviceStartReady = if (runtimeSnapshotAccepted) {
                                    resolveSnapshotStartReady(
                                        currentStartReady = it.deviceStartReady,
                                        snapshotStartReady = event.startReady,
                                        mergeContext = startReadyMergeContext,
                                    )
                                } else {
                                    it.deviceStartReady
                                },
                                deviceBaselineReady = if (runtimeSnapshotAccepted) event.baselineReady else it.deviceBaselineReady,
                                deviceReasonCode = nextReasonCode,
                                deviceSafetyEffectCode = nextSafetyEffectCode,
                                faultStatus = faultStatusFromReason(nextReasonCode),
                                safetyStatus = safetyStatusFromSnapshot(
                                    reasonCode = nextReasonCode,
                                    effectCode = nextSafetyEffectCode,
                                    runtimeState = nextDeviceState,
                                    waveOutputActive = nextWaveOutputActive,
                                ),
                                stableWeight = if (runtimeSnapshotAccepted) event.stableWeightKg ?: it.stableWeight else it.stableWeight,
                                stableWeightActive = if (runtimeSnapshotAccepted) event.baselineReady ?: it.stableWeightActive else it.stableWeightActive,
                                leaveProtectionEnabled = snapshotLeaveStopEnabled ?: it.leaveProtectionEnabled,
                                leaveProtectionSupported = if (snapshotLeaveStopEnabled != null) {
                                    true
                                } else {
                                    it.leaveProtectionSupported
                                },
                                leaveProtectionStateKnown = snapshotLeaveStopEnabled != null ||
                                    it.leaveProtectionStateKnown,
                                leaveProtectionAckConfirmed = if (snapshotLeaveStopEnabled != null) {
                                    false
                                } else {
                                    it.leaveProtectionAckConfirmed
                                },
                                leaveProtectionCapabilityVerified = snapshotLeaveStopEnabled != null ||
                                    it.leaveProtectionCapabilityVerified,
                            ).syncFormalWaveTruth().syncWaveControlFlags()
                        }.also {
                            reconcileTestSessionWithFormalWaveTruth(
                                source = if (_uiState.value.waveOutputActive) {
                                    "SNAPSHOT_WAVE_OUTPUT_ACTIVE"
                                } else {
                                    "SNAPSHOT_WAVE_OUTPUT_INACTIVE"
                                },
                                waveOutputActive = _uiState.value.waveOutputActive,
                                freqHz = event.currentFrequencyHz,
                                intensity = event.currentIntensity,
                            )
                        }
                        val acceptanceSnapshot = _uiState.value
                        val acceptanceSignature = listOf(
                            acceptanceSnapshot.devicePlatformModel,
                            acceptanceSnapshot.deviceStartReady,
                            acceptanceSnapshot.deviceBaselineReady,
                            acceptanceSnapshot.deviceLaserInstalled,
                            acceptanceSnapshot.deviceLaserAvailable,
                            acceptanceSnapshot.deviceProtectionDegraded,
                            acceptanceSnapshot.deviceConfigVerified,
                            stamped.epoch,
                        ).joinToString("|")
                        val snapshotProjectionChanged = acceptanceSignature != lastAcceptanceSnapshotSignature
                        if (snapshotProjectionChanged) {
                            lastAcceptanceSnapshotSignature = acceptanceSignature
                            DemoAcceptanceDiagnostics.event(
                                "SNAPSHOT_APPLIED",
                                "model" to acceptanceSnapshot.devicePlatformModel?.name,
                                "start_ready" to acceptanceSnapshot.deviceStartReady,
                                "baseline_ready" to acceptanceSnapshot.deviceBaselineReady,
                                "laser_installed" to acceptanceSnapshot.deviceLaserInstalled,
                                "laser_available" to acceptanceSnapshot.deviceLaserAvailable,
                                "protection_degraded" to acceptanceSnapshot.deviceProtectionDegraded,
                                "config_verified" to acceptanceSnapshot.deviceConfigVerified,
                                "epoch" to stamped.epoch,
                            )
                        }
                        if (!previousLaserFaultDialogVisible && _uiState.value.showLaserFaultDialog) {
                            DemoAcceptanceDiagnostics.event(
                                "LASER_FAULT_DIALOG_SHOWN",
                                "model" to _uiState.value.devicePlatformModel?.name,
                                "laser_available" to _uiState.value.deviceLaserAvailable,
                                "epoch" to stamped.epoch,
                            )
                        }
                        if (postWriteSnapshot) completeProfileRuntimeRefresh(stamped.epoch)
                    }

                    is Event.WaveOutput -> _uiState.update {
                        it.applyWaveOutputTransition(event.active)
                            .syncFormalWaveTruth()
                            .syncWaveControlFlags()
                    }.also {
                        if (!event.active) {
                            lastRequestedWaveParams = null
                            liveWaveParamSendJob?.cancel()
                        }
                        reconcileTestSessionWithFormalWaveTruth(
                            source = if (event.active) {
                                "EVT_WAVE_OUTPUT_ACTIVE"
                            } else {
                                "EVT_WAVE_OUTPUT_INACTIVE"
                            },
                            waveOutputActive = event.active,
                        )
                    }

                    is Event.CalibrationPoint -> handleCalibrationPoint(event, stamped.epoch, stamped.lastWrite)

                    is Event.EmptyDistanceResult -> {
                        if (_uiState.value.deviceConfigVerified) {
                            appendSystemLog("[EMPTY_DISTANCE_UI] ignored_legacy_reply raw=${event.raw}")
                            return@collect
                        }
                        if (!event.supported) {
                            emptyDistanceTimeoutJob?.cancel()
                            emptyDistanceTimeoutJob = null
                            _uiState.update {
                                it.copy(
                                    emptyDistance = EmptyDistanceState(),
                                    emptyDistanceControlSupported = false,
                                    lastAckOrError = event.raw,
                                )
                            }
                            appendSystemLog("[EMPTY_DISTANCE_UI] unsupported raw=${event.raw}")
                        } else if (!event.success) {
                            emptyDistanceTimeoutJob?.cancel()
                            emptyDistanceTimeoutJob = null
                            _uiState.update {
                                it.copy(
                                    emptyDistance = it.emptyDistance.copy(
                                        status = EmptyDistanceStatusUi.READBACK_MISMATCH,
                                        updatedAtMs = System.currentTimeMillis(),
                                    ),
                                    emptyDistanceControlSupported = true,
                                    lastAckOrError = formatNackMessage(event.reason ?: "UNKNOWN"),
                                )
                            }
                            appendSystemLog("[EMPTY_DISTANCE_UI] failure op=${event.operation ?: "UNKNOWN"} reason=${event.reason ?: "UNKNOWN"}")
                        } else {
                            val status = event.status?.uppercase()
                            val operation = event.operation?.uppercase()
                            val isFinalReadback = operation == "GET"
                            if (!isFinalReadback) {
                                // SET/CLEAR ACK confirms command acceptance only.
                                // The device record is authoritative after a
                                // second EMPTY:GET readback.
                                _uiState.update {
                                    it.copy(
                                        emptyDistance = it.emptyDistance.copy(
                                            status = EmptyDistanceStatusUi.PENDING,
                                            updatedAtMs = System.currentTimeMillis(),
                                        ),
                                        emptyDistanceControlSupported = true,
                                        lastAckOrError = event.raw,
                                    )
                                }
                                appendSystemLog(
                                    "[EMPTY_DISTANCE_UI] commandAck op=${operation ?: "UNKNOWN"}; requesting GET readback",
                                )
                                sendEmptyDistanceGet()
                            } else {
                                emptyDistanceTimeoutJob?.cancel()
                                emptyDistanceTimeoutJob = null
                                val current = _uiState.value.emptyDistance
                                val previousConfirmedDistanceMm = pendingEmptyDistancePreviousConfirmedMm
                                pendingEmptyDistancePreviousConfirmedMm = null
                                val expected = current.distanceMm
                                val readbackDistanceMm = event.distanceMm
                                val matchesPendingSet = status == "SET" &&
                                    current.status == EmptyDistanceStatusUi.PENDING &&
                                    expected != null && readbackDistanceMm != null &&
                                    kotlin.math.abs(expected - readbackDistanceMm) <=
                                        (event.toleranceMm ?: current.toleranceMm ?: 0.10f)
                                val nextState = when {
                                    status == "SET" && current.source == EmptyDistanceSourceUi.USER_SET &&
                                        expected != null && !matchesPendingSet -> current.copy(
                                            status = EmptyDistanceStatusUi.READBACK_MISMATCH,
                                            updatedAtMs = System.currentTimeMillis(),
                                        )
                                    status == "SET" -> calibrationSessionStore.markEmptyDistanceReadback(
                                        state = _uiState.value,
                                        distanceMm = event.distanceMm,
                                        backend = event.backend,
                                        toleranceMm = event.toleranceMm,
                                        nowMs = System.currentTimeMillis(),
                                    ).emptyDistance
                                    status == "UNSET" || status == "CLEARED" ||
                                        status == "NOT_SET" || status == "LEGACY" -> EmptyDistanceState()
                                    else -> EmptyDistanceState()
                                }
                                val emptyDistanceChanged = when {
                                    status == "UNSET" || status == "CLEARED" || status == "NOT_SET" ->
                                        previousConfirmedDistanceMm != null
                                    status == "SET" && previousConfirmedDistanceMm != null && readbackDistanceMm != null ->
                                        kotlin.math.abs(previousConfirmedDistanceMm - readbackDistanceMm) >
                                            (event.toleranceMm ?: current.toleranceMm ?: 0.10f)
                                    else -> false
                                }
                                _uiState.update { state ->
                                    var updated = state.copy(
                                        emptyDistance = nextState,
                                        emptyDistanceControlSupported = true,
                                        lastAckOrError = event.raw,
                                    )
                                    if (emptyDistanceChanged) {
                                        // Firmware invalidates a weight model when D_e
                                        // changes or is cleared. Mirror that fact in
                                        // the APP before rebuilding the fit UI.
                                        updated = calibrationSessionStore.rebuildComparison(
                                            updated.copy(
                                                latestModel = null,
                                                weightModel = WeightModelState(),
                                                preparedModel = null,
                                                writeModelStatus = null,
                                            ),
                                        )
                                    }
                                    updated
                                }
                                persistSessions()
                                appendSystemLog(
                                    "[EMPTY_DISTANCE_UI] readback op=GET status=${status ?: "UNKNOWN"} distance_mm=${event.distanceMm ?: "-"}",
                                )
                            }
                        }
                    }

                    is Event.WeightModelClearResult -> {
                        if (event.success) {
                            weightModelClearTimeoutJob?.cancel()
                            weightModelClearTimeoutJob = null
                            _uiState.update {
                                it.copy(
                                    weightModel = WeightModelState(),
                                    latestModel = null,
                                    weightModelClearSupported = true,
                                    writeModelStatus = null,
                                    lastAckOrError = event.raw,
                                )
                            }
                            appendSystemLog("[CAL_UI] clearWeightModelResult=SUCCESS emptyDistancePreserved=true")
                            persistSessions()
                            sendCalibrationGetModel()
                        } else {
                            weightModelClearTimeoutJob?.cancel()
                            weightModelClearTimeoutJob = null
                            _uiState.update {
                                it.copy(
                                    weightModel = it.weightModel.copy(status = WeightModelStatusUi.INVALID),
                                    weightModelClearSupported = event.supported,
                                    lastAckOrError = formatNackMessage(event.reason ?: "UNKNOWN"),
                                )
                            }
                            appendSystemLog("[CAL_UI] clearWeightModelResult=FAILURE reason=${event.reason ?: "UNKNOWN"}")
                        }
                    }

                    is Event.CalibrationModelReadError -> {
                        if (_uiState.value.isDeviceConfigWritePending || _uiState.value.profileRuntimeRefreshPending ||
                            profileSnapshotRefreshGate.predatesConfirmedSnapshot(stamped.epoch, stamped.lastWrite)
                        ) return@collect
                        val pending = pendingModelReadback
                        if (awaitingModelReadback) {
                            modelReadbackTimeoutJob?.cancel()
                            awaitingModelReadback = false
                            pendingModelReadback = null
                        }
                        emptyModelReadbackTimeoutJob?.cancel()
                        val afterEmpty = emptyModelRefreshEpoch == stamped.epoch
                        if (afterEmpty) {
                            emptyModelRefreshEpoch = null
                            emptyModelQuerySent = false
                            emptyModelInvalidatedEpoch = stamped.epoch
                        }
                        _uiState.update { state -> state.copy(
                            latestModel = null,
                            weightModel = WeightModelState(status = WeightModelStatusUi.READ_FAILED),
                            emptyModelReadbackPending = false,
                            emptyModelReadbackNeedsReconnect = afterEmpty || state.emptyModelReadbackNeedsReconnect,
                            writeModelStatus = pending?.let {
                                writeModelFeedback(WriteModelFeedbackKind.FAILURE,
                                    text(R.string.write_model_status_failure_with_reason, event.reason),
                                    it.type, event.reason)
                            } ?: state.writeModelStatus,
                            lastAckOrError = formatNackMessage(event.reason),
                        ) }
                    }
                    is Event.CalibrationModel -> {
                        if (_uiState.value.profileRuntimeRefreshPending ||
                            _uiState.value.isDeviceConfigWritePending
                        ) {
                            appendSystemLog("[CAL_UI] ignored_model_during_profile_verification")
                            return@collect
                        }
                        if (profileEmptyReadFailedEpoch == stamped.epoch) {
                            appendSystemLog("[CAL_UI] ignored_model_after_empty_get_failure")
                            return@collect
                        }
                        val explicitModelWriteReadback = awaitingModelReadback &&
                            pendingModelReadback?.let { modelReadbackMatches(it, event) } == true
                        if (shouldIgnoreModelReplyDuringEmptyRefresh(
                                refreshEpoch = emptyModelRefreshEpoch,
                                modelQuerySent = emptyModelQuerySent,
                                invalidatedEpoch = emptyModelInvalidatedEpoch,
                                replyEpoch = stamped.epoch,
                                modelReady = event.ready,
                                explicitModelWriteReadback = explicitModelWriteReadback,
                            )
                        ) {
                            appendSystemLog("[CAL_UI] ignored_model_during_or_after_empty_mutation ready=${event.ready}")
                            return@collect
                        }
                        if (emptyModelRefreshEpoch == stamped.epoch) {
                            emptyModelRefreshEpoch = null
                            emptyModelQuerySent = false
                            emptyModelReadbackTimeoutJob?.cancel()
                            emptyModelReadbackTimeoutJob = null
                        }
                        if (explicitModelWriteReadback) emptyModelInvalidatedEpoch = null
                        val type = event.type ?: CalibrationModelType.LINEAR
                        val latestModel = CalibrationModelUi(
                            type = type,
                            referenceDistance = event.referenceDistance ?: 0.0f,
                            c0 = event.c0 ?: 0.0f,
                            c1 = event.c1 ?: 1.0f,
                            c2 = event.c2 ?: 0.0f,
                            ready = event.ready,
                            raw = event.raw,
                        )
                        val pending = pendingModelReadback
                        val isReadback = awaitingModelReadback && pending != null
                        val readbackMatches = isReadback && modelReadbackMatches(pending!!, event)
                        val deviceWeightModel = if (isReadback && !readbackMatches) {
                            WeightModelState(
                                status = WeightModelStatusUi.READBACK_MISMATCH,
                                type = event.type,
                                a = event.c0,
                                b = event.c1,
                                c = event.c2,
                                updatedAtMs = System.currentTimeMillis(),
                            )
                        } else if (
                            event.ready == true &&
                            event.type != null &&
                            event.c0?.isFinite() == true &&
                            event.c1?.isFinite() == true &&
                            event.c2?.isFinite() == true
                        ) {
                            WeightModelState(
                                status = WeightModelStatusUi.SET,
                                type = event.type,
                                a = event.c0,
                                b = event.c1,
                                c = event.c2,
                                updatedAtMs = System.currentTimeMillis(),
                            )
                        } else {
                            WeightModelState(
                                status = WeightModelStatusUi.NOT_SET,
                                type = event.type,
                                a = event.c0,
                                b = event.c1,
                                c = event.c2,
                                updatedAtMs = System.currentTimeMillis(),
                            )
                        }
                        if (isReadback) {
                            awaitingModelReadback = false
                            modelReadbackTimeoutJob?.cancel()
                            modelReadbackTimeoutJob = null
                            pendingModelReadback = null
                        }
                        val readbackStatus = if (!isReadback) {
                            null
                        } else if (readbackMatches) {
                            appendSystemLog(
                                "[CAL_UI] readback result=success ref=${latestModel.referenceDistance} c0=${latestModel.c0} c1=${latestModel.c1} c2=${latestModel.c2} ready=${event.ready}",
                            )
                            writeModelFeedback(
                                kind = WriteModelFeedbackKind.SUCCESS,
                                message = text(
                                    R.string.write_model_status_success,
                                    modelTypeLabel(pending!!.type),
                                ),
                                modelType = pending.type,
                                rawReason = event.raw,
                            )
                        } else {
                            val reason = if (event.ready == false) "READBACK_NOT_READY" else "READBACK_MISMATCH"
                            appendSystemLog(
                                "[CAL_UI] readback result=failure reason=$reason expected=${pending!!.type} actual=${event.type} raw=${event.raw}",
                            )
                            writeModelFeedback(
                                kind = WriteModelFeedbackKind.FAILURE,
                                message = text(
                                    R.string.write_model_status_failure_with_reason,
                                    formatModelWriteFailure(reason),
                                ),
                                modelType = pending.type,
                                rawReason = reason,
                            )
                        }
                        _uiState.update { state ->
                            calibrationSessionStore.synchronizeModelSelectionUi(
                                state.copy(
                                    latestModel = latestModel.takeIf { event.ready == true },
                                    weightModel = deviceWeightModel,
                                    emptyModelReadbackPending = false,
                                    emptyModelReadbackNeedsReconnect = false,
                                    weightModelClearSupported = true,
                                    lastAckOrError = event.raw,
                                    writeModelStatus = readbackStatus ?: state.writeModelStatus,
                                ),
                            )
                        }
                        appendSystemLog(
                            "[CAL_UI] fetchedModel ref=${latestModel.referenceDistance} c0=${latestModel.c0} c1=${latestModel.c1} c2=${latestModel.c2} ready=${event.ready}",
                        )
                    }

                    is Event.Capabilities -> {
                        handleModelCapabilities(event, stamped.epoch, stamped.lastWrite)
                        val platformModel = platformModelFromCapabilities(event)
                        if (platformModel != null && platformModel != PlatformModel.BASE) {
                            preferredLaserPlatformModel = platformModel
                        }
                        _uiState.update { state ->
                            val fallStopEnabled = isFallStopEnabled(event)
                            val leaveProtectionSupported = isLeaveProtectionSupported(event)
                            val leaveProtectionEnabled = isLeaveProtectionEnabled(event)
                            state.copy(
                                protocolMode = mergeProtocolMode(
                                    currentMode = state.protocolMode,
                                    observedMode = ProtocolMode.PRIMARY,
                                ),
                                capabilityInfo = formatCapabilities(event),
                                motionSamplingModeEnabled = isMotionSamplingModeEnabled(event),
                                fallStopEnabled = fallStopEnabled ?: state.fallStopEnabled,
                                fallStopStateKnown = fallStopEnabled != null || state.fallStopStateKnown,
                                fallStopAckConfirmed = false,
                                fallStopCapabilityVerified = fallStopEnabled != null,
                                leaveProtectionSupported = leaveProtectionSupported ?: state.leaveProtectionSupported,
                                leaveProtectionEnabled = leaveProtectionEnabled ?: state.leaveProtectionEnabled,
                                leaveProtectionStateKnown = leaveProtectionEnabled != null ||
                                    state.leaveProtectionStateKnown,
                                leaveProtectionAckConfirmed = false,
                                leaveProtectionCapabilityVerified = leaveProtectionSupported != null ||
                                    leaveProtectionEnabled != null,
                            )
                        }
                    }

                    is Event.StreamSubscription -> {
                        _uiState.update {
                            it.copy(
                                lastAckOrError = event.raw,
                            )
                        }
                        appendSystemLog(
                            "[STREAM_CONTROL] ack enabled=${event.enabled} supported=${event.supported} rate_hz=${event.rateHz ?: "-"}",
                        )
                    }

                    // The legacy SET coroutine waits for this ACK and performs its own CAP readback.
                    is Event.DeviceConfig -> Unit

                    is Event.DegradedStart -> {
                        _uiState.update {
                            it.copy(
                                deviceDegradedStartAvailable = event.available,
                                deviceDegradedStartEnabled = event.enabled,
                                lastAckOrError = event.raw,
                            ).syncWaveControlFlags()
                        }
                    }

                    // Only the write coroutine can confirm the reply to its dispatched request.
                    is Event.FallStopProtection, is Event.LeaveProtection -> Unit

                    is Event.CalibrationZeroResult -> {
                        awaitingCalibrationZeroResult = false
                        calibrationZeroTimeoutJob?.cancel()
                        calibrationZeroTimeoutJob = null
                        awaitingModelWriteResult = false
                        awaitingModelReadback = false
                        pendingWriteModelType = null
                        pendingModelReadback = null
                        if (event.success) {
                            _uiState.update { state ->
                                calibrationSessionStore.reset(state).copy(
                                    // Legacy CAL:ZERO may still be emitted by an
                                    // older operator tool. Preserve independent
                                    // D_e while clearing the local weight truth.
                                    weightModel = WeightModelState(),
                                    latestModel = null,
                                    lastAckOrError = event.raw,
                                    captureStatus = captureFeedback(
                                        kind = CaptureFeedbackKind.SUCCESS,
                                        message = text(R.string.action_device_zero),
                                        rawReason = "CAL_ZERO",
                                    ),
                                )
                            }
                            appendSystemLog("[CAL_UI] calZeroResult=SUCCESS parametersCleared=true")
                        } else {
                            _uiState.update {
                                it.copy(
                                    lastAckOrError = formatNackMessage(event.reason ?: "UNKNOWN"),
                                    captureStatus = captureFeedback(
                                        kind = CaptureFeedbackKind.FAILURE,
                                        message = formatNackMessage(event.reason ?: "UNKNOWN"),
                                        rawReason = event.reason,
                                    ),
                                )
                            }
                            appendSystemLog("[CAL_UI] calZeroResult=FAILURE reason=${event.reason ?: "UNKNOWN"}")
                        }
                    }

                    is Event.CalibrationSetModelResult -> {
                        val systemLogs = mutableListOf<String>()
                        val activeModelType = event.type ?: pendingWriteModelType
                        val writeModelStatus = if (awaitingModelWriteResult) {
                            awaitingModelWriteResult = false
                            pendingWriteModelType = null
                            if (event.success) {
                                val expected = pendingModelReadback
                                if (expected != null) {
                                    systemLogs += "[CAL_UI] writeModel ack success selected=${activeModelType?.name ?: "UNKNOWN"} raw=${event.raw}; readback pending"
                                    beginModelReadback(expected)
                                    writeModelFeedback(
                                        kind = WriteModelFeedbackKind.PENDING,
                                        message = text(R.string.write_model_status_verifying),
                                        modelType = expected.type,
                                        rawReason = event.raw,
                                    )
                                } else {
                                    systemLogs += "[CAL_UI] writeModel ack success but no pending model for readback"
                                    writeModelFeedback(
                                        kind = WriteModelFeedbackKind.FAILURE,
                                        message = text(
                                            R.string.write_model_status_failure_with_reason,
                                            formatModelWriteFailure("READBACK_MISMATCH"),
                                        ),
                                        modelType = activeModelType,
                                        rawReason = "READBACK_MISMATCH",
                                    )
                                }
                            } else {
                                val reason = event.reason ?: "UNKNOWN"
                                pendingModelReadback = null
                                awaitingModelReadback = false
                                systemLogs += "[CAL_UI] writeModel ack failure selected=${activeModelType?.name ?: "UNKNOWN"} reason=$reason"
                                systemLogs += "[CAL_UI_BIND] buttonTextSource=writeModelStatus value=FAILURE"
                                systemLogs += "[CAL_UI_BIND] buttonVisualSource=writeModelStatus value=FAILURE"
                                systemLogs += "[CAL_UI_BIND] resultCardSource=writeModelStatus value=FAILURE"
                                systemLogs += "[CAL_UI] writeResult state=FAILURE visible=true reason=$reason"
                                writeModelFeedback(
                                    kind = WriteModelFeedbackKind.FAILURE,
                                    message = text(
                                        R.string.write_model_status_failure_with_reason,
                                        formatModelWriteFailure(reason),
                                    ),
                                    modelType = activeModelType,
                                    rawReason = reason,
                                )
                            }
                        } else {
                            null
                        }
                        _uiState.update {
                            it.copy(
                                lastAckOrError = if (event.success) {
                                    event.raw
                                } else {
                                    formatNackMessage(event.reason ?: "UNKNOWN")
                                },
                                writeModelStatus = writeModelStatus ?: it.writeModelStatus,
                            )
                        }
                        systemLogs.forEach(::appendSystemLog)
                    }

                    is Event.Ack -> {
                        val systemLogs = mutableListOf<String>()
                        val acknowledgedManualStop = wavePendingLifecycleStore.hasPendingStop &&
                            event.raw.equals("ACK:OK", ignoreCase = true)
                        val captureStatus = if (pendingCapture?.matches(stamped.epoch, stamped.lastWrite) == true) {
                            pendingCapture = null
                            calibrationCaptureTimeoutJob?.cancel()
                            calibrationCaptureTimeoutJob = null
                            systemLogs += "[CAL_AUDIT] captureAckUnexpected raw=${event.raw}"
                            captureFeedback(
                                kind = CaptureFeedbackKind.FAILURE,
                                message = text(R.string.capture_status_unexpected_ack, event.raw),
                                rawReason = event.raw,
                            )
                        } else {
                            null
                        }
                        val writeModelStatus = if (awaitingModelWriteResult) {
                            val modelType = pendingWriteModelType
                            awaitingModelWriteResult = false
                            pendingWriteModelType = null
                            val expected = pendingModelReadback
                            if (expected != null) {
                                systemLogs += "[CAL_UI] generic write ACK received model=${modelType?.name ?: "UNKNOWN"}; readback pending"
                                beginModelReadback(expected)
                                writeModelFeedback(
                                    kind = WriteModelFeedbackKind.PENDING,
                                    message = text(R.string.write_model_status_verifying),
                                    modelType = expected.type,
                                    rawReason = event.raw,
                                )
                            } else {
                                systemLogs += "[CAL_UI] generic write ACK has no pending model for readback"
                                writeModelFeedback(
                                    kind = WriteModelFeedbackKind.FAILURE,
                                    message = text(
                                        R.string.write_model_status_failure_with_reason,
                                        formatModelWriteFailure("READBACK_MISMATCH"),
                                    ),
                                    modelType = modelType,
                                    rawReason = "READBACK_MISMATCH",
                                )
                            }
                        } else {
                            null
                        }
                        _uiState.update {
                            val ackStopTargetState = if (acknowledgedManualStop) {
                                resolveOptimisticStopState(
                                    deviceStartReady = it.deviceStartReady,
                                    deviceBaselineReady = it.deviceBaselineReady,
                                    stableWeightActive = it.stableWeightActive,
                                    stableWeight = it.stableWeight,
                                )
                            } else {
                                it.deviceState
                            }
                            val nextState = if (acknowledgedManualStop) {
                                it.applyWaveOutputTransition(false).copy(
                                    deviceState = ackStopTargetState,
                                    deviceReasonCode = "NONE",
                                    deviceSafetyEffectCode = "NONE",
                                    safetyStatus = safetyStatusFromSnapshot(
                                        reasonCode = "NONE",
                                        effectCode = "NONE",
                                        runtimeState = ackStopTargetState,
                                        waveOutputActive = false,
                                    ),
                                )
                            } else {
                                it
                            }
                            nextState.copy(
                                lastAckOrError = event.raw,
                                captureStatus = captureStatus ?: nextState.captureStatus,
                                writeModelStatus = writeModelStatus ?: nextState.writeModelStatus,
                            ).syncFormalWaveTruth().syncWaveControlFlags()
                        }
                        if (acknowledgedManualStop) {
                            appendSystemLog("[TEST_SESSION] stop ack fallback applied")
                            reconcileTestSessionWithFormalWaveTruth(
                                source = "ACK_WAVE_STOP",
                                waveOutputActive = _uiState.value.waveOutputActive,
                            )
                        }
                        systemLogs.forEach(::appendSystemLog)
                    }

                    is Event.Nack -> {
                        val reason = event.reason.trim()
                        if (handleModelReadNack(reason, stamped.epoch, stamped.lastWrite)) return@collect
                        cancelPendingWaveStart("NACK:$reason")
                        cancelPendingWaveStop("NACK:$reason")
                        val systemLogs = mutableListOf<String>()
                        val captureStatus = if (pendingCapture?.matches(stamped.epoch, stamped.lastWrite) == true) {
                            pendingCapture = null
                            calibrationCaptureTimeoutJob?.cancel()
                            calibrationCaptureTimeoutJob = null
                            systemLogs += "[CAL_AUDIT] captureFailed reason=$reason"
                            captureFeedback(
                                kind = CaptureFeedbackKind.FAILURE,
                                message = formatCalibrationCaptureFailure(reason),
                                rawReason = reason,
                            )
                        } else {
                            null
                        }
                        val writeModelStatus = if (awaitingModelWriteResult) {
                            val modelType = pendingWriteModelType
                            awaitingModelWriteResult = false
                            pendingWriteModelType = null
                            systemLogs += "[CAL_UI] writeModel result=failure reason=$reason"
                            systemLogs += "[CAL_UI_BIND] buttonTextSource=writeModelStatus value=FAILURE"
                            systemLogs += "[CAL_UI_BIND] buttonVisualSource=writeModelStatus value=FAILURE"
                            systemLogs += "[CAL_UI_BIND] resultCardSource=writeModelStatus value=FAILURE"
                            writeModelFeedback(
                                kind = WriteModelFeedbackKind.FAILURE,
                                message = text(
                                    R.string.write_model_status_failure_with_reason,
                                    formatNackMessage(reason),
                                ),
                                modelType = modelType,
                                rawReason = reason,
                            )
                        } else {
                            null
                        }
                        _uiState.update {
                            it.copy(
                                lastAckOrError = formatNackMessage(reason),
                                captureStatus = captureStatus ?: it.captureStatus,
                                writeModelStatus = writeModelStatus ?: it.writeModelStatus,
                            )
                        }
                        systemLogs.forEach(::appendSystemLog)
                    }

                    is Event.Error -> {
                        val malformedProfile = event.reason.startsWith("MALFORMED_PROFILE_CONFIG")
                        if (malformedProfile) modelDiscovery.onProfileEvidence(stamped.epoch)
                        val identityError = modelDiscovery.stage == DeviceModelDiscovery.Stage.IDENTITY &&
                            stamped.lastWrite?.line == "DEVICE:IDENTITY?"
                        if (identityError || modelDiscovery.isConfigReply(stamped.epoch, stamped.lastWrite)) {
                            failModelRead("设备返回读取错误（${event.reason}），请重新读取")
                            return@collect
                        }
                        cancelPendingWaveStart("ERROR:${event.reason}")
                        cancelPendingWaveStop("ERROR:${event.reason}")
                        val systemLogs = mutableListOf<String>()
                        val captureStatus = if (pendingCapture?.matches(stamped.epoch, stamped.lastWrite) == true) {
                            pendingCapture = null
                            calibrationCaptureTimeoutJob?.cancel()
                            calibrationCaptureTimeoutJob = null
                            systemLogs += "[CAL_AUDIT] captureError reason=${event.reason}"
                            captureFeedback(
                                kind = CaptureFeedbackKind.FAILURE,
                                message = text(R.string.capture_status_send_failed, event.reason),
                                rawReason = event.reason,
                            )
                        } else {
                            null
                        }
                        val writeModelStatus = if (awaitingModelWriteResult) {
                            val modelType = pendingWriteModelType
                            awaitingModelWriteResult = false
                            pendingWriteModelType = null
                            systemLogs += "[CAL_UI] writeModel result=failure reason=${event.reason}"
                            systemLogs += "[CAL_UI_BIND] buttonTextSource=writeModelStatus value=FAILURE"
                            systemLogs += "[CAL_UI_BIND] buttonVisualSource=writeModelStatus value=FAILURE"
                            systemLogs += "[CAL_UI_BIND] resultCardSource=writeModelStatus value=FAILURE"
                            writeModelFeedback(
                                kind = WriteModelFeedbackKind.FAILURE,
                                message = text(
                                    R.string.write_model_status_failure_with_reason,
                                    text(R.string.write_model_status_send_failed_reason, event.reason),
                                ),
                                modelType = modelType,
                                rawReason = event.reason,
                            )
                        } else {
                            null
                        }
                        val unknownCommand = event.reason.contains("UNKNOWN", ignoreCase = true) ||
                            event.reason.contains("UNSUPPORTED", ignoreCase = true)
                        val emptyDistanceUnsupported = unknownCommand &&
                            _uiState.value.emptyDistanceControlSupported == null
                        val weightModelClearUnsupported = unknownCommand &&
                            _uiState.value.weightModel.status == WeightModelStatusUi.PENDING
                        if (emptyDistanceUnsupported ||
                            _uiState.value.emptyDistance.status == EmptyDistanceStatusUi.PENDING
                        ) {
                            emptyDistanceTimeoutJob?.cancel()
                            emptyDistanceTimeoutJob = null
                        }
                        if (weightModelClearUnsupported ||
                            _uiState.value.weightModel.status == WeightModelStatusUi.PENDING
                        ) {
                            weightModelClearTimeoutJob?.cancel()
                            weightModelClearTimeoutJob = null
                        }
                        val emptyDistancePending =
                            _uiState.value.emptyDistance.status == EmptyDistanceStatusUi.PENDING
                        val weightModelClearPending =
                            _uiState.value.weightModel.status == WeightModelStatusUi.PENDING
                        if (emptyDistancePending) {
                            pendingEmptyDistancePreviousConfirmedMm = null
                        }
                        _uiState.update {
                            it.copy(
                                lastAckOrError = text(R.string.message_error, event.reason),
                                captureStatus = captureStatus ?: it.captureStatus,
                                writeModelStatus = writeModelStatus ?: it.writeModelStatus,
                                emptyDistance = when {
                                    emptyDistanceUnsupported -> EmptyDistanceState()
                                    emptyDistancePending -> it.emptyDistance.copy(status = EmptyDistanceStatusUi.INVALID)
                                    else -> it.emptyDistance
                                },
                                emptyDistanceControlSupported = if (emptyDistanceUnsupported) false else it.emptyDistanceControlSupported,
                                weightModel = when {
                                    weightModelClearUnsupported -> WeightModelState()
                                    weightModelClearPending -> it.weightModel.copy(status = WeightModelStatusUi.INVALID)
                                    else -> it.weightModel
                                },
                                weightModelClearSupported = if (weightModelClearUnsupported) false else it.weightModelClearSupported,
                            )
                        }
                        systemLogs.forEach(::appendSystemLog)
                    }

                    else -> Unit
                }
            }
        }
    }

    private fun resetMeasurementDisplayState(forcePublish: Boolean = true) {
        measurementDisplayStore.reset()
        lastMeasurementDisplayPublishAtMs = 0L
        if (forcePublish) {
            publishMeasurementDisplay(force = true)
        }
    }

    private fun resetRawConsoleState(forcePublish: Boolean = true) {
        rawConsoleStore.reset()
        lastRawConsolePublishAtMs = 0L
        if (forcePublish) {
            publishRawConsole(force = true)
        }
    }

    private fun resetSessionStores(
        clearTestSession: Boolean = true,
        clearMotionSamplingSession: Boolean = true,
        forcePublish: Boolean = true,
    ) {
        if (clearTestSession) {
            testSessionStore = null
        }
        if (clearMotionSamplingSession) {
            motionSamplingSessionStore = null
            _uiState.update {
                it.copy(
                    isMotionSamplingActive = false,
                    motionSamplingSession = null,
                )
            }
        }
        lastTestSessionPanelPublishAtMs = 0L
        if (forcePublish) {
            publishTestSessionPanel(force = true)
        }
    }

    private fun publishMeasurementDisplay(force: Boolean = false) {
        val now = System.currentTimeMillis()
        if (!force && now - lastMeasurementDisplayPublishAtMs < DISPLAY_THROTTLE_MS) return
        lastMeasurementDisplayPublishAtMs = now
        val displayState = measurementDisplayStore.currentSnapshot().state

        _measurementDisplayState.value = displayState
        _uiState.update { current ->
            val backendChanged = !current.sensorBackend.isNullOrBlank() &&
                !displayState.sensorBackend.isNullOrBlank() &&
                !current.sensorBackend.equals(displayState.sensorBackend, ignoreCase = true)
            var next = current.copy(
                distance = displayState.distance,
                weight = displayState.weight,
                ma12 = displayState.ma12,
                measurementValid = displayState.measurementValid,
                distanceValid = displayState.distanceValid,
                weightValid = displayState.weightValid,
                distanceInvalidReason = displayState.distanceReason,
                weightInvalidReason = displayState.weightReason,
                sensorBackend = displayState.sensorBackend,
                lastMeasurementSequence = displayState.lastMeasurementSequence,
            )
            if (backendChanged) {
                next = calibrationSessionStore.invalidateEmptyDistanceForBackend(next, displayState.sensorBackend)
                // A backend switch invalidates the device-owned D_e and any
                // deployed weight model tied to that coordinate system. Keep
                // recorded points for later review, but do not show the old
                // model as current-device truth.
                next = calibrationSessionStore.rebuildComparison(
                    next.copy(
                        latestModel = null,
                        weightModel = WeightModelState(),
                        preparedModel = null,
                        writeModelStatus = null,
                    ),
                )
            }
            calibrationSessionStore.withCaptureAvailability(next)
        }
    }

    private fun publishRawConsole(force: Boolean = false) {
        val now = System.currentTimeMillis()
        if (!force && now - lastRawConsolePublishAtMs < RAW_LOG_PUBLISH_INTERVAL_MS) return
        lastRawConsolePublishAtMs = now
        _rawConsoleState.value = rawConsoleStore.currentState()
    }

    private fun publishTestSessionPanel(force: Boolean = false) {
        if (!shouldTrackTestSessionAutomation(_uiState.value)) {
            testSessionStore = null
            if (_uiState.value.testSessionNotice != null) {
                _uiState.update { it.copy(testSessionNotice = null) }
            }
            if (
                _testSessionPanelState.value.session != null ||
                _testSessionPanelState.value.notice != null
            ) {
                _testSessionPanelState.value = TestSessionPanelUiState()
            }
            lastTestSessionPanelPublishAtMs = System.currentTimeMillis()
            return
        }
        val now = System.currentTimeMillis()
        if (!force && now - lastTestSessionPanelPublishAtMs < TEST_SESSION_PANEL_PUBLISH_INTERVAL_MS) return
        lastTestSessionPanelPublishAtMs = now
        _testSessionPanelState.value = TestSessionPanelUiState(
            session = testSessionStore,
            notice = _uiState.value.testSessionNotice,
        )
    }

    private fun shouldConsumeMeasurementCarrier(sample: Event.StreamSample): Boolean {
        return measurementDisplayStore.shouldConsume(
            protocolMode = _uiState.value.protocolMode,
            sample = sample,
        )
    }

    private fun maybeLogMeasurementConsumeSummary(
        snapshot: DemoMeasurementTraceSnapshot,
        source: String,
        force: Boolean = false,
    ) {
        val total = snapshot.validCount + snapshot.invalidCount + snapshot.ignoredCount
        if (!force && total % MEASUREMENT_CONSUME_LOG_INTERVAL != 0L) return
        appendSystemLog(
            "[MEASUREMENT_CONSUME_SUMMARY] " +
                "source=$source " +
                "valid_count=${snapshot.validCount} " +
                "invalid_count=${snapshot.invalidCount} " +
                "ignored_count=${snapshot.ignoredCount} " +
                "last_seq=${snapshot.lastSeq ?: "-"} " +
                "last_distance=${snapshot.lastDistance ?: "-"} " +
                "last_weight=${snapshot.lastWeight ?: "-"} " +
                "last_invalid_reason=${snapshot.lastInvalidReason ?: "-"} " +
                "last_ignored_carrier=${snapshot.lastIgnoredCarrier?.name ?: "-"} " +
                "protocol_mode=${snapshot.lastProtocolMode?.name ?: _uiState.value.protocolMode.name}",
        )
    }

    private fun appendTestSessionSample(sample: TestSessionSampleUi) {
        if (!shouldTrackTestSessionAutomation(_uiState.value)) return
        testSessionStore = testSessionBridge.appendSample(
            session = testSessionStore,
            sample = sample,
        )
    }

    private fun sendCommand(command: Command, label: String) {
        val epoch = client.currentConnectionEpoch ?: return
        viewModelScope.launch {
            runCatching {
                client.send(command, expectedEpoch = epoch)
            }.onSuccess {
                if (client.currentConnectionEpoch != epoch) return@onSuccess
                _uiState.update { it.copy(lastAckOrError = text(R.string.message_sent, label)) }
            }.onFailure { error ->
                if (client.currentConnectionEpoch != epoch) return@onFailure
                _uiState.update {
                    it.copy(
                        lastAckOrError = text(
                            R.string.message_send_failed,
                            label,
                            error.message ?: text(R.string.common_not_available),
                        ),
                    )
                }
            }
        }
    }

    private fun isPreferredDevice(device: BleScanResult): Boolean {
        if (device.advertisesUartService) return true
        val name = device.name ?: return false
        return NAME_KEYWORDS.any { keyword -> name.contains(keyword, ignoreCase = true) }
    }

    private fun isScanActive(scanState: ScanState): Boolean {
        return scanState is ScanState.Scanning || scanState is ScanState.Results
    }

    private fun currentStatusLabel(connectionState: ConnectionState, isScanning: Boolean): String {
        return when {
            connectionState is ConnectionState.Connected -> text(R.string.connection_state_connected)
            connectionState is ConnectionState.Connecting ||
                connectionState is ConnectionState.DiscoveringServices ||
                connectionState is ConnectionState.Subscribing -> text(R.string.connection_state_connecting)

            isScanning -> text(R.string.connection_state_scanning)
            else -> text(R.string.connection_state_disconnected)
        }
    }

    private fun UiState.syncFormalWaveTruth(): UiState {
        return waveControlStateReducer.syncFormalWaveTruth(this)
    }

    private fun UiState.syncWaveControlFlags(): UiState {
        return waveControlStateReducer.syncWaveControlFlags(
            state = this,
            hasPendingStart = wavePendingLifecycleStore.hasPendingStart,
            hasPendingStop = wavePendingLifecycleStore.hasPendingStop,
        )
    }

    private fun UiState.applyWaveOutputTransition(nextWaveOutputActive: Boolean): UiState {
        return waveControlStateReducer.applyWaveOutputTransition(this, nextWaveOutputActive)
    }

    private fun UiState.resetWaveRuntime(): UiState {
        return copy(
            waveRuntimeStartMs = null,
            waveRuntimeElapsedMs = 0L,
        )
    }

    private fun startProfileDistanceExpiryWatchdog(epoch: Long) {
        profileDistanceExpiryJob = viewModelScope.launch {
            val startedAtMs = System.currentTimeMillis()
            while (client.currentConnectionEpoch == epoch && profileEpoch == epoch) {
                delay(1_000L)
                val last = profileDistanceLastAcceptedAtMs
                val now = System.currentTimeMillis()
                if ((last == 0L && now - startedAtMs > NO_STREAM_WARNING_TIMEOUT_MS) ||
                    (last != 0L && now - last > NO_STREAM_WARNING_TIMEOUT_MS)
                ) {
                    consecutiveProfileSamples = 0
                    _uiState.update { it.copy(profileDistanceReady = false, profileDistanceFault = true) }
                }
            }
        }
    }

    private fun sampleMatchesVerifiedProfile(sample: Event.StreamSample): Boolean {
        if (sample.carrier != MeasurementCarrier.FORMAL_EVT_STREAM) return false
        val expectedBackend = when (_uiState.value.deviceSensorProfile) {
            SensorProfile.J100_485 -> "LASER_485"
            SensorProfile.CYD3S1612_IIC -> "CYD3S1612_IIC"
            else -> return false
        }
        return sample.sensorBackend.equals(expectedBackend, ignoreCase = true)
    }

    /** Setup feedback only. ESP32 remains the authority for EMPTY:SET_CURRENT freshness. */
    private fun updateProfileDistanceReadiness(sample: Event.StreamSample, epoch: Long, nowMs: Long) {
        val state = _uiState.value
        val expectedBackend = when (state.deviceSensorProfile) {
            SensorProfile.J100_485 -> "LASER_485"
            SensorProfile.CYD3S1612_IIC -> "CYD3S1612_IIC"
            else -> null
        }
        val sequence = sample.sequence
        val measuredDistance = sample.distance
        val acceptable = profileEpoch == epoch && state.deviceConfigVerified &&
            state.devicePlatformModel == PlatformModel.PLUS &&
            state.streamSubscriptionConfirmed && expectedBackend != null &&
            sample.carrier == MeasurementCarrier.FORMAL_EVT_STREAM &&
            sample.sensorBackend.equals(expectedBackend, ignoreCase = true) &&
            sample.distanceValid && measuredDistance?.isFinite() == true && measuredDistance > 0f &&
            sequence != null && (profileObservedSequence == null || sequence > profileObservedSequence!!)
        if (!acceptable) {
            consecutiveProfileSamples = 0
            _uiState.update { it.copy(profileDistanceReady = false, profileDistanceFault = true) }
            return
        }
        if (profileDistanceLastAcceptedAtMs == 0L ||
            nowMs - profileDistanceLastAcceptedAtMs > NO_STREAM_WARNING_TIMEOUT_MS
        ) consecutiveProfileSamples = 0
        profileObservedSequence = sequence
        profileDistanceLastAcceptedAtMs = nowMs
        consecutiveProfileSamples++
        val ready = consecutiveProfileSamples >= SETUP_DISTANCE_CONFIRM_SAMPLES
        if (state.profileDistanceReady != ready || state.profileDistanceFault) {
            _uiState.update { it.copy(profileDistanceReady = ready, profileDistanceFault = false) }
            appendSystemLog("[SENSOR_SETUP] distance_ready=$ready profile=${state.deviceSensorProfile} backend=${sample.sensorBackend} seq=$sequence")
        }
    }

    private fun onStreamSample(sample: Event.StreamSample, epoch: Long) {
        if (!shouldConsumeMeasurementCarrier(sample)) {
            val ignoredSequence = sample.sequence
            val ignoredSnapshot = measurementTrace.recordIgnored(
                sequence = ignoredSequence,
                carrier = sample.carrier,
                protocolMode = _uiState.value.protocolMode,
            )
            if (ignoredSequence != null && ignoredSequence % MEASUREMENT_CONSUME_LOG_INTERVAL == 0L) {
                appendSystemLog(
                    "[LAYER:MEASUREMENT_CONSUME] ignored carrier=${sample.carrier.name} mode=${_uiState.value.protocolMode.name}",
                )
            }
            maybeLogMeasurementConsumeSummary(
                snapshot = ignoredSnapshot,
                source = "ignored_carrier",
                force = ignoredSequence == null,
            )
            return
        }

        val now = System.currentTimeMillis()
        updateProfileDistanceReadiness(sample, epoch, now)
        if (telemetrySessionStartMs == 0L) {
            telemetrySessionStartMs = now
        }
        lastStreamAtMs = now
        streamWatchdogJob?.cancel()
        if (_uiState.value.streamWarning != null) {
            _uiState.update { it.copy(streamWarning = null) }
        }
        val distance = sample.distance
            ?.takeIf { sample.distanceValid && it.isFinite() }
        if (distance == null) {
            val invalidSequence = sample.sequence
            val invalidSnapshot = measurementTrace.recordInvalid(
                sequence = invalidSequence,
                distance = sample.distance,
                weight = sample.weight,
                reason = sample.distanceReason ?: sample.reason,
            )
            measurementDisplayStore.applyInvalid(sample)
            publishMeasurementDisplay(force = true)
            if (invalidSequence != null &&
                invalidSequence % MEASUREMENT_CONSUME_LOG_INTERVAL == 0L
            ) {
                appendSystemLog(
                    "[LAYER:MEASUREMENT_CONSUME] seq=$invalidSequence valid=0 reason=${sample.reason ?: "INVALID"}",
                )
            }
            maybeLogMeasurementConsumeSummary(
                snapshot = invalidSnapshot,
                source = "invalid_sample",
                force = invalidSequence == null,
            )
            return
        }

        // Distance remains consumable when the firmware has no usable weight
        // model (for example immediately after CAL:ZERO). The combined
        // measurement is then invalid, but the distance is still displayed,
        // recorded and eligible for the 0 kg calibration anchor.
        val weight = sample.weight
            ?.takeIf { sample.weightValid && it.isFinite() }
        val completeSample = sample.valid && weight != null
        val sampleSequence = sample.sequence
        val currentState = _uiState.value
        val currentSignals = sessionCaptureSignals
        val samplingAppendResult = motionSamplingStore.appendRow(
            session = motionSamplingSessionStore,
            state = currentState,
            sample = sample,
            nowMs = now,
        )
        motionSamplingSessionStore = samplingAppendResult.session
        val samplingRow = samplingAppendResult.row
        val displaySnapshot = measurementDisplayStore.applySample(
            sample = sample,
            nowMs = now,
            telemetrySessionStartMs = telemetrySessionStartMs,
            stableWeight = currentState.stableWeight.takeIf { currentState.stableWeightActive },
            stableWeightActive = currentState.stableWeightActive,
        )
        val point = displaySnapshot.latestPoint ?: return
        val measurementSnapshot = if (completeSample && weight != null) {
            measurementTrace.recordValid(
                sequence = sampleSequence,
                distance = distance,
                weight = weight,
            )
        } else {
            measurementTrace.recordInvalid(
                sequence = sampleSequence,
                distance = distance,
                weight = weight,
                reason = sample.weightReason ?: sample.reason ?: "WEIGHT_INVALID",
            )
        }
        val trackTestSessions = shouldTrackTestSessionAutomation(currentState)
        val testSessionSample = if (trackTestSessions) {
            buildTestSessionSample(
                telemetryPoint = point,
                signals = currentSignals,
            )
        } else {
            null
        }
        testSessionSample?.let(::appendTestSessionSample)
        samplingRow?.let {
            _uiState.update { state ->
                state.copy(motionSamplingSession = motionSamplingSessionStore)
            }
            persistSessions()
        }
        publishMeasurementDisplay()
        if (trackTestSessions) {
            publishTestSessionPanel()
        }

        if (currentSignals.pendingEventAux != null) {
            sessionCaptureSignals = sessionCaptureSignals.copy(pendingEventAux = null)
        }

        samplingRow?.let { row ->
            if (row.sampleIndex % MOTION_SAMPLE_LOG_INTERVAL == 0) {
                appendSystemLog("[MOTION_SAMPLE] row captured count=${row.sampleIndex}")
            }
        }

        if (sampleSequence != null &&
            sampleSequence % MEASUREMENT_CONSUME_LOG_INTERVAL == 0L
        ) {
            appendSystemLog(
                "[LAYER:MEASUREMENT_CONSUME] seq=$sampleSequence distance_valid=1 weight_valid=${if (weight != null) 1 else 0} distance=$distance weight=${weight ?: "-"} ma12=${sample.ma12?.toString() ?: "-"}",
            )
        }
        maybeLogMeasurementConsumeSummary(
            snapshot = measurementSnapshot,
            source = if (completeSample) "valid_sample" else "distance_only_sample",
            force = sampleSequence == null ||
                measurementSnapshot.validCount + measurementSnapshot.invalidCount == 1L,
        )

        if (_uiState.value.isRecording) {
            viewModelScope.launch(Dispatchers.IO) {
                recordingMutex.withLock {
                    recordingSession?.let { session ->
                        runCatching {
                            recorder.appendRow(session, point)
                        }.onFailure { error ->
                            _uiState.update {
                                calibrationSessionStore.withCaptureAvailability(
                                    it.copy(
                                        isRecording = false,
                                        recordingStatus = text(
                                            R.string.recording_failed,
                                            error.message ?: text(R.string.common_not_available),
                                        ),
                                    ),
                                )
                            }
                            runCatching { recorder.stopSession(session) }
                            recordingSession = null
                            appendSystemLog("[CAL_UI] recording=false pointRecordEnabled=false")
                        }
                    }
                }
            }
        }
    }

    private fun startNewTestSession(
        freq: Int,
        intensity: Int,
    ) {
        if (!shouldTrackTestSessionAutomation(_uiState.value)) return
        testSessionStore = testSessionBridge.startSession(
            freq = freq,
            intensity = intensity,
            fallStopEnabled = _uiState.value.fallStopEnabled,
            signals = sessionCaptureSignals,
        )
        publishTestSessionPanel(force = true)
        appendSystemLog("[TEST_SESSION] started id=${testSessionStore?.sessionId ?: "-"}")
    }

    private fun confirmPendingWaveStart(
        source: String,
        freq: Int? = null,
        intensity: Int? = null,
    ) {
        val pending = wavePendingLifecycleStore.startRequest ?: return
        if (testSessionStore?.status == TestSessionStatusUi.RECORDING) {
            wavePendingLifecycleStore.clearStart()
            cancelPendingWaveTruthRefreshIfIdle()
            _uiState.update { it.syncWaveControlFlags() }
            return
        }

        val trackTestSessions = shouldTrackTestSessionAutomation(_uiState.value)
        if (!trackTestSessions) {
            wavePendingLifecycleStore.clearStart()
            cancelPendingWaveTruthRefreshIfIdle()
            _uiState.update {
                it.copy(testSessionNotice = null).syncWaveControlFlags()
            }
            return
        }

        startNewTestSession(
            freq = freq ?: pending.freq,
            intensity = intensity ?: pending.intensity,
        )
        wavePendingLifecycleStore.clearStart()
        cancelPendingWaveTruthRefreshIfIdle()
        _uiState.update {
            it.copy(
                testSessionNotice = text(R.string.test_session_notice_started),
            ).syncWaveControlFlags()
        }
        publishTestSessionPanel(force = true)
        appendSystemLog(
            "[TEST_SESSION] start confirmed source=$source latency_ms=${System.currentTimeMillis() - pending.requestedAtMs}",
        )
    }

    private fun cancelPendingWaveStart(source: String) {
        val pending = wavePendingLifecycleStore.clearStart() ?: return
        cancelPendingWaveTruthRefreshIfIdle()
        val trackTestSessions = shouldTrackTestSessionAutomation(_uiState.value)
        _uiState.update {
            if (trackTestSessions) {
                it.syncWaveControlFlags()
            } else {
                it.copy(testSessionNotice = null).syncWaveControlFlags()
            }
        }
        if (!trackTestSessions) return
        appendSystemLog(
            "[TEST_SESSION] start pending cleared source=$source latency_ms=${System.currentTimeMillis() - pending.requestedAtMs}",
        )
    }

    private fun stagePendingWaveStopCompletion(
        result: String,
        stopReason: String,
        stopSource: String,
    ) {
        wavePendingLifecycleStore.stageStopCompletion(
            result = result,
            stopReason = stopReason,
            stopSource = stopSource,
        )
        if (!_uiState.value.waveOutputActive) {
            confirmPendingWaveStop("TRUTH_ALREADY_INACTIVE")
        }
    }

    private fun confirmPendingWaveStop(source: String) {
        val stopConsumption = wavePendingLifecycleStore.consumeStop()
        val pending = stopConsumption.request
        val completion = stopConsumption.completion
        cancelPendingWaveTruthRefreshIfIdle()
        val trackTestSessions = shouldTrackTestSessionAutomation(_uiState.value)
        _uiState.update {
            if (trackTestSessions) {
                it.syncWaveControlFlags()
            } else {
                it.copy(testSessionNotice = null).syncWaveControlFlags()
            }
        }
        if (!trackTestSessions) return
        completion?.let {
            finishTestSessionIfRecording(
                result = it.result,
                stopReason = it.stopReason,
                stopSource = it.stopSource,
            )
        }
        pending?.let {
            appendSystemLog(
                "[TEST_SESSION] stop confirmed source=$source latency_ms=${System.currentTimeMillis() - it.requestedAtMs}",
            )
        }
    }

    private fun cancelPendingWaveStop(source: String) {
        val pending = wavePendingLifecycleStore.clearStop()
        cancelPendingWaveTruthRefreshIfIdle()
        val trackTestSessions = shouldTrackTestSessionAutomation(_uiState.value)
        _uiState.update {
            if (trackTestSessions) {
                it.syncWaveControlFlags()
            } else {
                it.copy(testSessionNotice = null).syncWaveControlFlags()
            }
        }
        if (!trackTestSessions) return
        pending?.let {
            appendSystemLog(
                "[TEST_SESSION] stop pending cleared source=$source latency_ms=${System.currentTimeMillis() - it.requestedAtMs}",
            )
        }
    }

    private fun ensureTestSessionStartedFromFormalTruth(
        source: String,
        freqHz: Float? = null,
        intensity: Int? = null,
    ) {
        if (!testSessionBridge.shouldStartFromFormalTruth(
                trackTestSessions = shouldTrackTestSessionAutomation(_uiState.value),
                session = testSessionStore,
            )
        ) return
        startNewTestSession(
            freq = testSessionBridge.resolveFormalSessionFrequency(
                freqHz = freqHz,
                signals = sessionCaptureSignals,
                fallbackFreq = _uiState.value.freq,
            ),
            intensity = intensity ?: sessionCaptureSignals.intensity ?: _uiState.value.intensity,
        )
        _uiState.update {
            it.copy(
                testSessionNotice = text(R.string.test_session_notice_started),
            ).syncWaveControlFlags()
        }
        publishTestSessionPanel(force = true)
        appendSystemLog("[TEST_SESSION] formal truth started source=$source")
    }

    private fun reconcileTestSessionWithFormalWaveTruth(
        source: String,
        waveOutputActive: Boolean,
        freqHz: Float? = null,
        intensity: Int? = null,
    ) {
        if (waveOutputActive) {
            cancelPendingWaveStop("${source}_ACTIVE")
            confirmPendingWaveStart(
                source = source,
                freq = freqHz?.roundToInt(),
                intensity = intensity,
            )
            ensureTestSessionStartedFromFormalTruth(
                source = source,
                freqHz = freqHz,
                intensity = intensity,
            )
            return
        }

        if (testSessionBridge.shouldFinishForInactiveTruth(
                session = testSessionStore,
                hasPendingStopRequest = wavePendingLifecycleStore.hasPendingStop,
                hasPendingStopCompletion = wavePendingLifecycleStore.hasPendingStopCompletion,
            )
        ) {
            ensurePendingWaveStopCompletionForInactiveTruth()
            confirmPendingWaveStop(source)
        }
    }

    private fun ensurePendingWaveStopCompletionForInactiveTruth() {
        if (!testSessionBridge.shouldStageInactiveStopCompletion(
                session = testSessionStore,
                hasPendingStopCompletion = wavePendingLifecycleStore.hasPendingStopCompletion,
            )
        ) return
        val stopPlan = testSessionBridge.buildInactiveStopPlan(sessionCaptureSignals)
        stagePendingWaveStopCompletion(
            result = stopPlan.result,
            stopReason = stopPlan.stopReason,
            stopSource = stopPlan.stopSource,
        )
    }

    private fun hasPendingWaveLifecycleTruthRefresh(): Boolean {
        return wavePendingLifecycleStore.hasPendingLifecycle
    }

    private fun currentSnapshotStartReadyMergeContext(): SnapshotStartReadyMergeContext {
        return if (hasPendingWaveLifecycleTruthRefresh()) {
            SnapshotStartReadyMergeContext.CONTROL_LIFECYCLE_REFRESH
        } else {
            SnapshotStartReadyMergeContext.AUTHORITATIVE
        }
    }

    private fun schedulePendingWaveTruthRefresh(source: String) {
        if (!_uiState.value.isConnected || _uiState.value.protocolMode != ProtocolMode.PRIMARY) return
        waveTruthRefreshJob?.cancel()
        val refreshJob = viewModelScope.launch {
            repeat(PENDING_WAVE_TRUTH_REFRESH_ATTEMPTS) {
                if (!_uiState.value.isConnected || _uiState.value.protocolMode != ProtocolMode.PRIMARY) {
                    return@launch
                }
                if (!hasPendingWaveLifecycleTruthRefresh()) {
                    return@launch
                }
                try {
                    client.send(Command.SnapshotQuery)
                } catch (error: Throwable) {
                    if (error is CancellationException) {
                        throw error
                    }
                    if (!hasPendingWaveLifecycleTruthRefresh()) {
                        return@launch
                    }
                    appendSystemLog(
                        "[TEST_SESSION] truth refresh failed source=$source reason=${error.message ?: "UNKNOWN"}",
                    )
                    return@launch
                }
                delay(PENDING_WAVE_TRUTH_REFRESH_INTERVAL_MS)
            }
        }
        waveTruthRefreshJob = refreshJob
        refreshJob.invokeOnCompletion {
            if (waveTruthRefreshJob === refreshJob) {
                waveTruthRefreshJob = null
            }
        }
    }

    private fun cancelPendingWaveTruthRefreshIfIdle() {
        if (!hasPendingWaveLifecycleTruthRefresh()) {
            waveTruthRefreshJob?.cancel()
            waveTruthRefreshJob = null
        }
    }

    private fun finishTestSessionIfRecording(
        result: String,
        stopReason: String,
        stopSource: String = sessionCaptureSignals.stopSource,
        finalMainState: String? = sessionCaptureSignals.mainState,
        finalAbnormalDurationMs: Long? = sessionCaptureSignals.abnormalDurationMs,
        finalDangerDurationMs: Long? = sessionCaptureSignals.dangerDurationMs,
    ) {
        val finishResult = testSessionBridge.finishIfRecording(
            session = testSessionStore,
            result = result,
            stopReason = stopReason,
            stopSource = stopSource,
            finalMainState = finalMainState,
            finalAbnormalDurationMs = finalAbnormalDurationMs,
            finalDangerDurationMs = finalDangerDurationMs,
        )
        testSessionStore = finishResult.session
        publishTestSessionPanel(force = true)
        finishResult.finishedSessionId?.let { sessionId ->
            appendSystemLog(
                "[TEST_SESSION] finished id=$sessionId result=$result stop_reason=$stopReason stop_source=$stopSource",
            )
        }
    }

    private fun handleSessionLogLine(line: String) {
        when (val event = SessionLogParser.parse(line)) {
            is SessionLogEvent.TestStart -> {
                if (!shouldTrackTestSessionAutomation(_uiState.value)) {
                    sessionCaptureSignals = sessionCaptureSignals.copy(
                        testId = event.testId ?: sessionCaptureSignals.testId,
                        freqHz = event.freqHz ?: sessionCaptureSignals.freqHz,
                        intensity = event.intensity ?: sessionCaptureSignals.intensity,
                        intensityNorm = event.intensityNorm ?: sessionCaptureSignals.intensityNorm,
                        stableWeight = event.stableWeight ?: sessionCaptureSignals.stableWeight,
                    )
                    return
                }
                sessionCaptureSignals = sessionCaptureSignals.copy(
                    testId = event.testId ?: sessionCaptureSignals.testId,
                    freqHz = event.freqHz ?: sessionCaptureSignals.freqHz,
                    intensity = event.intensity ?: sessionCaptureSignals.intensity,
                    intensityNorm = event.intensityNorm ?: sessionCaptureSignals.intensityNorm,
                    stableWeight = event.stableWeight ?: sessionCaptureSignals.stableWeight,
                )
                testSessionStore = testSessionBridge.applyTestStart(testSessionStore, event)
                publishTestSessionPanel(force = true)
            }

            is SessionLogEvent.MainState -> {
                sessionCaptureSignals = sessionCaptureSignals.copy(
                    mainState = event.state,
                    stableWeight = event.stableWeight ?: sessionCaptureSignals.stableWeight,
                    mainMa12 = event.mainMa12 ?: sessionCaptureSignals.mainMa12,
                    deviation = event.deviation ?: sessionCaptureSignals.deviation,
                    ratio = event.ratio ?: sessionCaptureSignals.ratio,
                    abnormalDurationMs = event.abnormalDurationMs ?: sessionCaptureSignals.abnormalDurationMs,
                    dangerDurationMs = event.dangerDurationMs ?: sessionCaptureSignals.dangerDurationMs,
                )
            }

            is SessionLogEvent.EventAux -> {
                sessionCaptureSignals = sessionCaptureSignals.copy(pendingEventAux = event.eventAux)
            }

            is SessionLogEvent.RiskAdvisory -> {
                sessionCaptureSignals = sessionCaptureSignals.copy(riskAdvisory = event.advisory)
            }

            is SessionLogEvent.AutoStop -> {
                if (!shouldTrackTestSessionAutomation(_uiState.value)) return
                _uiState.update {
                    it.copy(testSessionNotice = text(R.string.test_session_notice_auto_stopped, event.stopReason))
                }
                publishTestSessionPanel(force = true)
            }

            is SessionLogEvent.StopSummary -> {
                val trackTestSessions = shouldTrackTestSessionAutomation(_uiState.value)
                testSessionStore = testSessionBridge.applyStopSummary(
                    session = testSessionStore,
                    event = event,
                    trackTestSessions = trackTestSessions,
                )
                if (trackTestSessions) {
                    _uiState.update {
                        it.copy(
                            testSessionNotice = text(
                                R.string.test_session_notice_summary_received,
                                event.result,
                                event.stopReason,
                            ),
                        )
                    }
                    publishTestSessionPanel(force = true)
                }
                sessionCaptureSignals = sessionCaptureSignals.copy(
                    testId = event.testId ?: sessionCaptureSignals.testId,
                    freqHz = event.freqHz ?: sessionCaptureSignals.freqHz,
                    intensity = event.intensity ?: sessionCaptureSignals.intensity,
                    intensityNorm = event.intensityNorm ?: sessionCaptureSignals.intensityNorm,
                    baselineReady = event.baselineReady ?: sessionCaptureSignals.baselineReady,
                    stableWeight = event.stableWeight ?: sessionCaptureSignals.stableWeight,
                    mainState = event.finalMainState ?: sessionCaptureSignals.mainState,
                    stopReason = event.stopReason,
                    stopSource = event.stopSource ?: sessionCaptureSignals.stopSource,
                    abnormalDurationMs = event.finalAbnormalDurationMs ?: sessionCaptureSignals.abnormalDurationMs,
                    dangerDurationMs = event.finalDangerDurationMs ?: sessionCaptureSignals.dangerDurationMs,
                )
            }

            null -> Unit
        }
    }

    private fun buildTestSessionSample(
        telemetryPoint: TelemetryPointUi,
        signals: SessionCaptureSignals,
    ): TestSessionSampleUi? {
        return testSessionBridge.buildSample(
            session = testSessionStore,
            telemetryPoint = telemetryPoint,
            signals = signals,
        )
    }

    private fun startStreamWatchdog(connectAtMs: Long) {
        streamWatchdogJob?.cancel()
        streamWatchdogJob = viewModelScope.launch {
            delay(NO_STREAM_WARNING_TIMEOUT_MS)
            val state = _uiState.value
            if (!state.isConnected || lastStreamAtMs >= connectAtMs) return@launch
            if (formalMeasurementPlaneIsOptionalForCurrentDeliverySubset(state)) {
                val profileLabel = if (isBaseDeliveryProfile(state)) {
                    "BASE"
                } else {
                    "PLUS degraded-start"
                }
                appendRawLog("SYS", "INFO measurement plane intentionally optional on $profileLabel delivery path")
                return@launch
            }

            val warning = text(R.string.warning_no_stream_data)
            val debug = "state=${state.connectionState.javaClass.simpleName}, notifyEnabled=${state.notifyEnabled}, " +
                "notifyError=${state.notifyError ?: "-"}, capability=${state.capabilityInfo ?: "-"}"
            _uiState.update {
                it.copy(
                    streamWarning = warning,
                    lastAckOrError = warning,
                )
            }
            appendRawLog("SYS", "WARN $warning | $debug")
        }
    }

    private fun formatCapabilityInfo(result: CapabilityResult): String {
        return result.capabilities?.let(::formatCapabilities)
            ?: result.reason
            ?: text(R.string.common_not_available)
    }

    private fun formatCapabilities(capabilities: Event.Capabilities): String {
        if (capabilities.values.isEmpty()) return capabilities.raw
        return capabilities.values.entries.joinToString(", ") { (key, value) -> "$key=$value" }
    }

    private fun platformModelFromCapabilities(capabilities: Event.Capabilities): PlatformModel? {
        return parsePlatformModel(capabilities.values["PLATFORM_MODEL"])
    }

    private fun isSupportedDeviceConfigSelection(
        platformModel: PlatformModel,
        laserInstalled: Boolean,
    ): Boolean {
        return when (platformModel) {
            PlatformModel.BASE -> !laserInstalled
            PlatformModel.PLUS, PlatformModel.PRO, PlatformModel.ULTRA -> laserInstalled
        }
    }

    private fun isMotionSamplingModeEnabled(capabilities: Event.Capabilities): Boolean {
        return parseCapabilityBoolean(capabilities.values["MOTION_SAMPLING_MODE"]) ?: false
    }

    private fun isStreamControlSupported(capabilities: Event.Capabilities?): Boolean {
        return parseCapabilityBoolean(capabilities?.values?.get("STREAM_CONTROL_SUPPORTED")) ?: false
    }

    private fun isFallStopEnabled(capabilities: Event.Capabilities): Boolean? {
        parseCapabilityBoolean(capabilities.values["FALL_STOP_ENABLED"])?.let { return it }
        val suppressed = parseCapabilityBoolean(capabilities.values["FALL_ACTION_SUPPRESSED"]) ?: return null
        return !suppressed
    }

    private fun isLeaveProtectionSupported(capabilities: Event.Capabilities): Boolean? {
        return parseCapabilityBoolean(capabilities.values["LEAVE_STOP_SUPPORTED"])
    }

    private fun isLeaveProtectionEnabled(capabilities: Event.Capabilities): Boolean? {
        return parseCapabilityBoolean(capabilities.values["LEAVE_STOP_ENABLED"])
    }

    private fun enableDemoRealtimeStreamIfSupported(capabilities: Event.Capabilities?) {
        val epoch = client.currentConnectionEpoch ?: return
        if (_uiState.value.streamSubscriptionConfirmed || profileStreamSubscriptionGate.isPendingFor(epoch)) return
        _uiState.update { it.copy(streamSubscriptionConfirmed = false, profileDistanceReady = false) }
        if (!isStreamControlSupported(capabilities)) {
            appendSystemLog("[STREAM_CONTROL] skip reason=capability_not_supported")
            appendSystemLog(
                "[STREAM_SUBSCRIPTION_RESULT] enabled=false rate_hz=$DEMO_STREAM_RATE_HZ acked=false source=connect reason=capability_not_supported",
            )
            return
        }
        val requestSerial = profileStreamSubscriptionGate.start(epoch)
        viewModelScope.launch {
            runCatching {
                appendSystemLog("[STREAM_CONTROL] request enabled=true rate_hz=$DEMO_STREAM_RATE_HZ source=connect")
                client.setStreamSubscriptionAndAwaitAck(
                    enabled = true,
                    rateHz = DEMO_STREAM_RATE_HZ,
                )
            }.onSuccess { ack ->
                if (client.currentConnectionEpoch != epoch ||
                    !profileStreamSubscriptionGate.complete(epoch, requestSerial)
                ) {
                    return@onSuccess
                }
                val confirmed = ack.enabled && ack.supported && ack.rateHz == DEMO_STREAM_RATE_HZ
                _uiState.update { it.copy(lastAckOrError = ack.raw,
                    streamSubscriptionConfirmed = confirmed, profileDistanceReady = false) }
                if (confirmed && _uiState.value.deviceConfigVerified && _uiState.value.deviceSensorProfile != SensorProfile.NONE) {
                    profileDistanceExpiryJob?.cancel()
                    startProfileDistanceExpiryWatchdog(epoch)
                }
                appendSystemLog(
                    "[STREAM_CONTROL] enabled=${ack.enabled} supported=${ack.supported} rate_hz=${ack.rateHz ?: "-"} source=connect",
                )
                appendSystemLog(
                    "[STREAM_SUBSCRIPTION_RESULT] enabled=${ack.enabled} rate_hz=${ack.rateHz ?: "-"} acked=true source=connect supported=${ack.supported}",
                )
            }.onFailure { throwable ->
                if (client.currentConnectionEpoch != epoch ||
                    !profileStreamSubscriptionGate.complete(epoch, requestSerial)
                ) {
                    return@onFailure
                }
                _uiState.update { it.copy(streamSubscriptionConfirmed = false, profileDistanceReady = false) }
                appendSystemLog("[STREAM_CONTROL] enable_failed reason=${throwable.message ?: throwable.javaClass.simpleName}")
                appendSystemLog(
                    "[STREAM_SUBSCRIPTION_RESULT] enabled=false rate_hz=$DEMO_STREAM_RATE_HZ acked=false source=connect reason=${throwable.message ?: throwable.javaClass.simpleName}",
                )
            }
        }
    }

    private fun parseCapabilityBoolean(raw: String?): Boolean? {
        return when (raw?.trim()?.uppercase()) {
            "1", "TRUE", "ON", "ENABLED" -> true
            "0", "FALSE", "OFF", "DISABLED" -> false
            else -> null
        }
    }

    private fun parsePlatformModel(raw: String?): PlatformModel? {
        return when (raw?.trim()?.uppercase()) {
            "BASE" -> PlatformModel.BASE
            "PLUS" -> PlatformModel.PLUS
            "PRO" -> PlatformModel.PRO
            "ULTRA" -> PlatformModel.ULTRA
            else -> null
        }
    }

    private suspend fun probeCapabilitiesWithRetry(source: String, expectedEpoch: Long): CapabilityResult? {
        delay(CAPABILITY_PROBE_INITIAL_DELAY_MS)
        if (client.currentConnectionEpoch != expectedEpoch) return null

        val firstProbe = runCatching {
            client.capabilityProbe(expectedEpoch = expectedEpoch)
        }.onFailure { error ->
            if (error is CancellationException && error !is TimeoutCancellationException) throw error
            if (client.currentConnectionEpoch != expectedEpoch) return null
            appendSystemLog(
                text(
                    R.string.log_capability_probe_failed,
                    error.message ?: text(R.string.common_not_available),
                ),
            )
        }.getOrNull()

        if (client.currentConnectionEpoch != expectedEpoch ||
            !_uiState.value.isConnected || firstProbe?.mode == ProtocolMode.PRIMARY
        ) {
            return firstProbe
        }

        appendSystemLog(
            "[DEVICE_TRUTH] capability probe retry source=$source first_mode=${firstProbe?.mode?.name ?: "UNKNOWN"}",
        )
        delay(CAPABILITY_PROBE_RETRY_DELAY_MS)

        if (client.currentConnectionEpoch != expectedEpoch) return null
        if (source == "connect" && modelDiscovery.stage != DeviceModelDiscovery.Stage.CAP) return firstProbe
        val retryProbe = runCatching {
            client.capabilityProbe(timeoutMs = CAPABILITY_PROBE_RETRY_TIMEOUT_MS, expectedEpoch = expectedEpoch)
        }.onFailure { error ->
            if (error is CancellationException && error !is TimeoutCancellationException) throw error
            if (client.currentConnectionEpoch != expectedEpoch) return null
            appendSystemLog(
                text(
                    R.string.log_capability_probe_failed,
                    error.message ?: text(R.string.common_not_available),
                ),
            )
        }.getOrNull()

        return retryProbe ?: firstProbe
    }

    private fun refreshRuntimeAfterProfileWrite() {
        val epoch = client.currentConnectionEpoch ?: return
        // A profile switch resets the device's STREAM subscription.
        enableDemoRealtimeStreamIfSupported(lastConnectionCapabilities)
        viewModelScope.launch {
            val probe = probeCapabilitiesWithRetry(source = "refresh", expectedEpoch = epoch)
            if (client.currentConnectionEpoch != epoch || !_uiState.value.isConnected) return@launch
            lastConnectionCapabilities = probe?.capabilities ?: lastConnectionCapabilities
            if (!_uiState.value.streamSubscriptionConfirmed) {
                enableDemoRealtimeStreamIfSupported(lastConnectionCapabilities)
            }
            if (!profileSnapshotRefreshGate.needsRequestFor(epoch)) return@launch
            if (probe?.mode == ProtocolMode.PRIMARY && probe.capabilities != null) {
                requestProfileSnapshotRefresh(epoch)
            } else {
                appendSystemLog("[DEVICE_CONFIG] post_write_cap_unverified epoch=$epoch")
                _uiState.update { it.copy(modelReadRetryAvailable = true, deviceConfigStatus = "设备能力读取失败，请重新读取") }
            }
        }
    }

    private fun requestProfileSnapshotRefresh(epoch: Long) {
        if (client.currentConnectionEpoch != epoch) return
        val serial = profileSnapshotRefreshGate.beginRequest(epoch) ?: return
        viewModelScope.launch {
            try {
                client.sendTracked(Command.SnapshotQuery, expectedEpoch = epoch) { stamp ->
                    profileSnapshotRefreshGate.onDispatch(epoch, serial, stamp)
                }
            } catch (error: Exception) {
                if (error is CancellationException && error !is TimeoutCancellationException) throw error
                if (client.currentConnectionEpoch != epoch || !profileSnapshotRefreshGate.requestFailed(epoch, serial)) return@launch
                profileConfigTimeoutJob?.cancel()
                appendSystemLog("[DEVICE_CONFIG] post_write_snapshot_send_failed reason=${error.message ?: "UNKNOWN"}")
                _uiState.update { it.copy(modelReadRetryAvailable = true, deviceConfigStatus = "设备状态读取失败，请重新读取") }
            }
        }
    }

    private fun completeProfileRuntimeRefresh(epoch: Long) {
        if (client.currentConnectionEpoch != epoch || !_uiState.value.profileRuntimeRefreshPending) return
        profileConfigTimeoutJob?.cancel()
        _uiState.update { state ->
            val status = if (state.modelReadRetryAvailable || state.deviceConfigStatus == "正在读取设备状态") {
                state.confirmedPlatformModel?.let { "设备已确认：${it.name}" }
            } else state.deviceConfigStatus
            state.copy(profileRuntimeRefreshPending = false, modelReadRetryAvailable = !state.deviceConfigVerified && !state.legacyModelConfirmed, deviceConfigStatus = status)
        }
        if (_uiState.value.deviceConfigVerified) sendCalibrationGetModel()
    }

    private fun requestSnapshotRefresh() {
        if (!_uiState.value.isConnected) {
            return
        }
        if (!shouldAttemptPrimarySnapshotRefresh(_uiState.value.protocolMode)) {
            return
        }
        val epoch = client.currentConnectionEpoch ?: return
        viewModelScope.launch {
            runCatching {
                client.send(Command.SnapshotQuery, expectedEpoch = epoch)
            }.onFailure { error ->
                if (client.currentConnectionEpoch != epoch) return@onFailure
                appendSystemLog(
                    text(
                        R.string.device_truth_refresh_failed,
                        error.message ?: text(R.string.common_not_available),
                    ),
                )
            }
        }
    }

    private fun formatNackMessage(reason: String): String {
        val hint = when (reason.uppercase()) {
            "NOT_ARMED" -> text(R.string.nack_hint_not_armed)
            "FAULT_LOCKED" -> text(R.string.nack_hint_fault_locked)
            "UNSUPPORTED" -> text(R.string.nack_hint_unsupported)
            else -> null
        }
        return if (hint == null) {
            text(R.string.message_nack, reason)
        } else {
            text(R.string.message_nack_with_hint, reason, hint)
        }
    }

    private fun startBlockedMessage(state: UiState): String {
        return when (state.waveStartAvailability()) {
            WaveStartAvailabilityUi.DISCONNECTED -> text(R.string.wave_bar_hint_disconnected)
            WaveStartAvailabilityUi.START_PENDING -> text(R.string.wave_bar_hint_start_pending)
            WaveStartAvailabilityUi.STOP_PENDING -> text(R.string.wave_bar_hint_stop_pending)
            WaveStartAvailabilityUi.RUNNING -> text(R.string.wave_bar_hint_running)
            WaveStartAvailabilityUi.INVALID_PARAMETERS -> text(R.string.wave_bar_hint_invalid_values)
            WaveStartAvailabilityUi.LEFT_PLATFORM_BLOCKED -> text(R.string.wave_bar_hint_left_platform)
            WaveStartAvailabilityUi.ABNORMAL_STOP_BLOCKED -> text(R.string.wave_bar_hint_abnormal_stop)
            WaveStartAvailabilityUi.SAFETY_BLOCKED -> text(
                R.string.wave_bar_hint_recoverable_pause,
                state.safetyStatus.reason,
            )

            WaveStartAvailabilityUi.NOT_READY -> text(R.string.wave_bar_hint_not_ready)
            WaveStartAvailabilityUi.READY -> text(R.string.wave_bar_hint_ready)
        }
    }

    private fun formatCalibrationCaptureFailure(reason: String): String {
        return when (reason.uppercase()) {
            "NOT_STABLE" -> text(R.string.capture_status_not_stable)
            "INVALID_SAMPLE" -> text(R.string.capture_status_invalid_sample)
            "INVALID_STABLE_BASELINE" -> text(R.string.capture_status_invalid_stable_baseline)
            "INVALID_REFERENCE_WEIGHT" -> text(R.string.capture_status_invalid_reference)
            else -> text(R.string.capture_status_generic_failure, reason)
        }
    }

    private fun formatModelWriteFailure(reason: String): String {
        return when (reason.uppercase()) {
            "INVALID_MODEL" -> text(R.string.message_invalid_model_values)
            "NON_MONOTONIC" -> text(R.string.write_model_status_non_monotonic)
            "READBACK_MISMATCH" -> text(R.string.write_model_status_readback_mismatch)
            "READBACK_NOT_READY" -> text(R.string.write_model_status_readback_not_ready)
            "READBACK_SEND_FAILED" -> text(R.string.write_model_status_send_failed_reason, "readback")
            "INVALID_PARAM" -> text(R.string.message_invalid_model_values)
            else -> formatNackMessage(reason)
        }
    }

    private fun describeCaptureUnavailable(state: UiState): String {
        return when {
            !state.isConnected -> text(R.string.capture_unavailable_disconnected)
            !isCaptureReferenceValid(state.captureReferenceInput) -> text(R.string.capture_status_invalid_reference)
            !hasCaptureDistanceSnapshot(state) -> text(R.string.capture_unavailable_no_live_distance)
            else -> text(R.string.capture_unavailable_generic)
        }
    }

    private fun captureFeedback(
        kind: CaptureFeedbackKind,
        message: String,
        rawReason: String? = null,
    ): CaptureFeedbackUi {
        return CaptureFeedbackUi(
            kind = kind,
            message = message,
            rawReason = rawReason,
        )
    }

    private fun isCaptureReferenceValid(input: String): Boolean {
        val value = input.toFloatOrNull() ?: return false
        return value.isFinite() && value >= 0.0f
    }

    private fun hasCaptureDistanceSnapshot(state: UiState): Boolean {
        val distance = state.distance
        return distance != null &&
            distance.isFinite() &&
            state.distanceValid
    }

    private fun hasVisibleCaptureQuality(state: UiState): Boolean {
        val distance = state.distance
        val weight = state.weight
        return distance != null &&
            weight != null &&
            distance.isFinite() &&
            weight.isFinite() &&
            state.measurementValid &&
            state.streamWarning == null
    }

    private fun buildCapturePreconditionLog(state: UiState): String {
        return "[CAL_APP] preconditions " +
            "recording=${state.isRecording} " +
            "connected=${state.isConnected} " +
            "stableVisible=${state.stableWeightActive} " +
            "refValid=${isCaptureReferenceValid(state.captureReferenceInput)} " +
            "distancePresent=${hasCaptureDistanceSnapshot(state)} " +
            "qualityVisible=${hasVisibleCaptureQuality(state)}"
    }

    private fun buildCalibrationCaptureAttemptLog(state: UiState, route: String): String {
        return "[CAL_CAPTURE_ATTEMPT] " +
            "route=$route " +
            "recording=${state.isRecording} " +
            "connected=${state.isConnected} " +
            "ref_valid=${isCaptureReferenceValid(state.captureReferenceInput)} " +
            "distance_present=${hasCaptureDistanceSnapshot(state)} " +
            "quality_visible=${hasVisibleCaptureQuality(state)} " +
            "live_seq=${state.lastMeasurementSequence ?: "-"} " +
            "live_distance=${state.distance ?: "-"} " +
            "live_weight=${state.weight ?: "-"}"
    }

    private fun buildCalibrationCaptureFailureLog(
        state: UiState,
        route: String,
        reason: String,
    ): String {
        return "[CAL_CAPTURE_RESULT] " +
            "result=failure " +
            "reason=$reason " +
            "point_count=${state.calibrationPoints.size} " +
            "route=$route " +
            "distance_mm=- " +
            "reference_weight=${state.captureReferenceInput.toFloatOrNull() ?: "-"} " +
            "live_seq=${state.lastMeasurementSequence ?: "-"}"
    }

    private fun buildCalibrationCaptureResultLog(result: String, point: CalibrationPointUi): String {
        return "[CAL_CAPTURE_RESULT] " +
            "result=$result " +
            "point_count=${_uiState.value.calibrationPoints.size} " +
            "route=${point.captureRoute.name} " +
            "distance_mm=${point.distanceMm} " +
            "reference_weight=${point.referenceWeightKg} " +
            "live_seq=${_uiState.value.lastMeasurementSequence ?: "-"}"
    }

    private fun defaultSafetyStatus(): SafetyStatusUi {
        return SafetyStatusUi(
            meaning = text(R.string.safety_meaning_none),
            source = text(R.string.safety_source_none),
            sourceCode = "NONE",
        )
    }

    private fun faultCodeFromReason(reasonCode: String): Int? {
        return when (reasonCode.uppercase()) {
            "NONE" -> 0
            "USER_LEFT_PLATFORM" -> 100
            "FALL_SUSPECTED" -> 101
            "BLE_DISCONNECTED" -> 102
            "MEASUREMENT_UNAVAILABLE" -> 200
            else -> null
        }
    }

    private fun faultStatusFromReason(reasonCode: String): FaultStatusUi {
        val code = faultCodeFromReason(reasonCode)
        return when {
            code != null -> faultStatusFromCode(code)
            reasonCode.equals("NONE", ignoreCase = true) -> FaultStatusUi()
            else -> FaultStatusUi(
                code = -1,
                label = safetyReasonLabel(reasonCode),
                codeName = reasonCode.uppercase(),
                severity = FaultSeverityUi.INFO,
            )
        }
    }

    private fun safetyStatusFromSnapshot(
        reasonCode: String,
        effectCode: String,
        runtimeState: DeviceState,
        waveOutputActive: Boolean,
    ): SafetyStatusUi {
        val normalizedReason = reasonCode.ifBlank { "NONE" }
        val normalizedEffect = effectCode.ifBlank { "NONE" }
        val meaningRes = when {
            normalizedReason.equals("BLE_DISCONNECTED", ignoreCase = true) -> R.string.safety_meaning_reconnect_needed
            normalizedEffect.equals(SafetyEffect.RECOVERABLE_PAUSE.name, ignoreCase = true) -> R.string.safety_meaning_recoverable_pause
            normalizedEffect.equals(SafetyEffect.ABNORMAL_STOP.name, ignoreCase = true) -> R.string.safety_meaning_abnormal_stop
            normalizedEffect.equals(SafetyEffect.WARNING_ONLY.name, ignoreCase = true) -> R.string.safety_meaning_warning_only
            else -> R.string.safety_meaning_none
        }
        val severity = when {
            normalizedReason.equals("BLE_DISCONNECTED", ignoreCase = true) -> FaultSeverityUi.WARNING
            normalizedEffect.equals(SafetyEffect.RECOVERABLE_PAUSE.name, ignoreCase = true) -> FaultSeverityUi.WARNING
            normalizedEffect.equals(SafetyEffect.ABNORMAL_STOP.name, ignoreCase = true) -> FaultSeverityUi.BLOCKING
            normalizedEffect.equals(SafetyEffect.WARNING_ONLY.name, ignoreCase = true) -> FaultSeverityUi.INFO
            else -> FaultSeverityUi.NONE
        }
        val sourceCode = if (normalizedReason.equals("NONE", ignoreCase = true) &&
            normalizedEffect.equals("NONE", ignoreCase = true)
        ) {
            "SNAPSHOT:NONE"
        } else {
            "SNAPSHOT"
        }
        return SafetyStatusUi(
            reason = safetyReasonLabel(normalizedReason),
            reasonCode = normalizedReason,
            effect = safetyEffectLabel(normalizedEffect),
            effectCode = normalizedEffect,
            runtimeState = runtimeStateLabel(runtimeState.name),
            runtimeCode = runtimeState.name,
            waveState = waveStateLabel(currentWaveStateCode(waveOutputActive)),
            waveCode = currentWaveStateCode(waveOutputActive),
            meaning = text(meaningRes),
            source = if (sourceCode == "SNAPSHOT:NONE") {
                text(R.string.safety_source_none)
            } else {
                text(R.string.safety_source_protocol)
            },
            sourceCode = sourceCode,
            severity = severity,
            code = faultCodeFromReason(normalizedReason),
            raw = "SNAPSHOT",
        )
    }

    private fun safetyStatusFromEvent(event: Event.Safety): SafetyStatusUi {
        val reasonCode = event.reason.ifBlank { "NONE" }
        val effectCode = event.effect.name
        val runtimeCode = event.state.name
        val waveCode = event.wave.name
        val meaningRes = when {
            event.reason.equals("BLE_DISCONNECTED", ignoreCase = true) -> R.string.safety_meaning_reconnect_needed
            event.effect == SafetyEffect.RECOVERABLE_PAUSE -> R.string.safety_meaning_recoverable_pause
            event.effect == SafetyEffect.ABNORMAL_STOP -> R.string.safety_meaning_abnormal_stop
            event.effect == SafetyEffect.WARNING_ONLY -> R.string.safety_meaning_warning_only
            else -> R.string.safety_meaning_unknown
        }
        val severity = when {
            event.reason.equals("BLE_DISCONNECTED", ignoreCase = true) -> FaultSeverityUi.WARNING
            event.effect == SafetyEffect.RECOVERABLE_PAUSE -> FaultSeverityUi.WARNING
            event.effect == SafetyEffect.ABNORMAL_STOP -> FaultSeverityUi.BLOCKING
            event.effect == SafetyEffect.WARNING_ONLY -> FaultSeverityUi.INFO
            else -> FaultSeverityUi.INFO
        }
        return SafetyStatusUi(
            reason = safetyReasonLabel(reasonCode),
            reasonCode = reasonCode,
            effect = safetyEffectLabel(effectCode),
            effectCode = effectCode,
            runtimeState = runtimeStateLabel(runtimeCode),
            runtimeCode = runtimeCode,
            waveState = waveStateLabel(waveCode),
            waveCode = waveCode,
            meaning = text(meaningRes),
            source = text(R.string.safety_source_protocol),
            sourceCode = "EVT:SAFETY",
            severity = severity,
            code = event.code,
            raw = event.raw,
        )
    }

    private fun transportDisconnectSafetyStatus(detail: String): SafetyStatusUi {
        return SafetyStatusUi(
            reason = safetyReasonLabel("BLE_DISCONNECTED"),
            reasonCode = "BLE_DISCONNECTED",
            effect = safetyEffectLabel(SafetyEffect.WARNING_ONLY.name),
            effectCode = SafetyEffect.WARNING_ONLY.name,
            runtimeState = runtimeStateLabel("DISCONNECTED"),
            runtimeCode = "DISCONNECTED",
            waveState = waveStateLabel("UNKNOWN"),
            waveCode = "UNKNOWN",
            meaning = text(R.string.safety_meaning_reconnect_needed),
            source = text(R.string.safety_source_transport),
            sourceCode = "BLE transport",
            severity = FaultSeverityUi.WARNING,
            code = 102,
            raw = detail,
        )
    }

    private fun formatSafetyStatusMessage(status: SafetyStatusUi): String {
        return text(
            R.string.message_safety_event,
            "${status.reason} (${status.reasonCode})",
            "${status.effect} (${status.effectCode})",
            status.meaning.ifBlank { text(R.string.safety_meaning_unknown) },
        )
    }

    private fun writeModelFeedback(
        kind: WriteModelFeedbackKind,
        message: String,
        modelType: CalibrationModelType? = null,
        rawReason: String? = null,
    ): WriteModelFeedbackUi {
        return WriteModelFeedbackUi(
            kind = kind,
            message = message,
            modelType = modelType,
            rawReason = rawReason,
        )
    }

    private fun modelTypeLabel(type: CalibrationModelType?): String {
        return when (type) {
            CalibrationModelType.LINEAR -> text(R.string.model_type_linear)
            CalibrationModelType.QUADRATIC -> text(R.string.model_type_quadratic)
            null -> text(R.string.common_not_available)
        }
    }

    private fun clearStableBaseline() {
        _uiState.update { it.copy(stableWeight = null, stableWeightActive = false) }
    }

    private fun sanitizeWaveInput(value: String): String {
        return value.filter(Char::isDigit).take(3)
    }

    // Clamp typed values immediately so out-of-range numbers never linger in the UI field.
    private fun sanitizeAndClampWaveInput(
        value: String,
        min: Int,
        max: Int,
    ): String {
        val sanitized = sanitizeWaveInput(value)
        val parsed = sanitized.toIntOrNull() ?: return sanitized
        return parsed.coerceIn(min, max).toString()
    }

    private fun normalizeWaveInput(
        input: String,
        fallback: Int,
        min: Int,
        max: Int,
    ): Int {
        return (input.toIntOrNull() ?: fallback).coerceIn(min, max)
    }

    private fun shouldAutoSendLiveWaveParams(state: UiState): Boolean {
        return state.isConnected &&
            state.waveOutputActive &&
            !state.isWaveStartPending &&
            !state.isWaveStopPending
    }

    private fun parseLiveWaveParams(state: UiState): Pair<Int, Int>? {
        val freq = state.freqInput.toIntOrNull() ?: return null
        val intensity = state.intensityInput.toIntOrNull() ?: return null
        if (freq !in WAVE_FREQUENCY_MIN..WAVE_FREQUENCY_MAX) return null
        if (intensity !in WAVE_INTENSITY_MIN..WAVE_INTENSITY_MAX) return null
        return freq to intensity
    }

    private fun scheduleLiveWaveParamSend(
        trigger: String,
        immediate: Boolean = false,
    ) {
        liveWaveParamSendJob?.cancel()
        val state = _uiState.value
        if (!shouldAutoSendLiveWaveParams(state)) {
            return
        }

        val pendingParams = parseLiveWaveParams(state) ?: return
        if (lastRequestedWaveParams == pendingParams) {
            return
        }

        liveWaveParamSendJob = viewModelScope.launch {
            if (!immediate) {
                delay(LIVE_WAVE_PARAM_SEND_DEBOUNCE_MS)
            }

            val latestState = _uiState.value
            if (!shouldAutoSendLiveWaveParams(latestState)) {
                return@launch
            }

            val latestParams = parseLiveWaveParams(latestState) ?: return@launch
            if (lastRequestedWaveParams == latestParams) {
                return@launch
            }

            val (freq, intensity) = latestParams
            runCatching {
                client.send(Command.WaveSet(freqHz = freq, intensity = intensity))
            }.onSuccess {
                lastRequestedWaveParams = latestParams
                _uiState.update {
                    it.copy(
                        freq = freq,
                        intensity = intensity,
                        lastAckOrError = text(R.string.message_sent, "WAVE:SET"),
                    )
                }
                appendSystemLog(
                    "[WAVE_UI] live update trigger=$trigger freq=$freq intensity=$intensity",
                )
            }.onFailure { error ->
                _uiState.update {
                    it.copy(
                        lastAckOrError = text(
                            R.string.message_send_failed,
                            "WAVE:SET",
                            error.message ?: text(R.string.common_not_available),
                        ),
                    )
                }
            }
        }
    }

    private fun shouldClearStableBaseline(
        reasonCode: String,
        code: Int?,
    ): Boolean {
        return reasonCode.equals("USER_LEFT_PLATFORM", ignoreCase = true) || code == 100
    }

    private fun stopMotionSamplingIfActive(reason: String) {
        val stopResult = motionSamplingStore.stop(
            session = motionSamplingSessionStore,
            nowMs = System.currentTimeMillis(),
        )
        motionSamplingSessionStore = stopResult.session
        _uiState.update { state ->
            if (!state.isMotionSamplingActive) {
                state.copy(motionSamplingSession = motionSamplingSessionStore)
            } else {
                state.copy(
                    isMotionSamplingActive = false,
                    motionSamplingSession = motionSamplingSessionStore,
                    motionSamplingStatus = reason,
                )
            }
        }
        persistSessions()
        stopResult.stoppedSessionId?.let { sessionId ->
            appendSystemLog("[MOTION_SAMPLE] session stopped id=$sessionId rows=${stopResult.stoppedRowCount}")
        }
    }

    private fun stopRecordingIfActive(reason: String) {
        if (recordingSession == null) return
        viewModelScope.launch(Dispatchers.IO) {
            recordingMutex.withLock {
                val session = recordingSession ?: return@withLock
                runCatching {
                    recorder.stopSession(session)
                }
                recordingSession = null
                _uiState.update {
                    calibrationSessionStore.withCaptureAvailability(
                        it.copy(
                            isRecording = false,
                            recordingStatus = reason,
                            recordingDestination = null,
                        ),
                    )
                }
                appendSystemLog(reason)
                appendSystemLog("[CAL_UI] recording=false pointRecordEnabled=${_uiState.value.canCaptureCalibrationPoint}")
            }
        }
    }

    private fun appendSystemLog(message: String) {
        appendRawLog("SYS", message)
    }

    private fun appendRawLog(direction: String, payload: String, forcePublish: Boolean = false) {
        val appendResult = rawConsoleStore.append(
            direction = direction,
            payload = payload,
            forcePublish = forcePublish,
            trackTestSessions = shouldTrackTestSessionAutomation(_uiState.value),
        )
        publishRawConsole(force = appendResult.forcePublish)
    }

    private fun shouldAppendIncomingRawLine(line: String): Boolean {
        return rawConsoleStore.shouldAppendIncomingRawLine(
            line = line,
            verboseStreamLogsEnabled = _uiState.value.verboseStreamLogsEnabled,
        )
    }

    private fun text(@StringRes resId: Int, vararg args: Any): String {
        return getApplication<Application>().getString(resId, *args)
    }

    private fun requiredAppPermissions(): List<String> {
        val permissions = mutableListOf<String>()
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            permissions += listOf(
                Manifest.permission.BLUETOOTH_SCAN,
                Manifest.permission.BLUETOOTH_CONNECT,
            )
        } else {
            permissions += Manifest.permission.ACCESS_FINE_LOCATION
        }
        if (Build.VERSION.SDK_INT <= Build.VERSION_CODES.P) {
            permissions += Manifest.permission.WRITE_EXTERNAL_STORAGE
        }
        return permissions
    }

    private fun hasPermission(permission: String): Boolean {
        return ContextCompat.checkSelfPermission(getApplication(), permission) == PackageManager.PERMISSION_GRANTED
    }

    private fun appVersionName(): String {
        val application = getApplication<Application>()
        val packageInfo = application.packageManager.getPackageInfo(application.packageName, 0)
        return packageInfo.versionName ?: text(R.string.common_not_available)
    }

    override fun onCleared() {
        stopMotionSamplingIfActive(text(R.string.motion_sampling_status_stopped_disconnect))
        persistenceWriteJob?.cancel()
        runBlocking(Dispatchers.IO) {
            profileHistoryFlushJobs.toList().joinAll()
            val remaining = synchronized(inFlightProfileFlushes) { inFlightProfileFlushes.values.toList() }
            (remaining + listOfNotNull(pendingPersistence)).sortedBy { it.serial }.forEach { pending ->
                saveProfileSnapshot(pending)
            }
        }
        pendingPersistence = null
        profileConfigTimeoutJob?.cancel()
        profileDistanceExpiryJob?.cancel()
        profileHistoryLoadJob?.cancel()
        streamWatchdogJob?.cancel()
        waveTruthRefreshJob?.cancel()
        liveWaveParamSendJob?.cancel()
        legacyModelWriteJob?.cancel()
        emptyModelReadbackTimeoutJob?.cancel()
        runCatching {
            recordingSession?.let { recorder.stopSession(it) }
        }
        recordingSession = null
        client.close()
        super.onCleared()
    }

    companion object {
        private const val CALIBRATION_REQUEST_TIMEOUT_MS = 10_000L
        private const val PERSISTENCE_DEBOUNCE_MS = 250L
        private const val PERSISTENCE_MAX_DELAY_MS = 5_000L
        private val NAME_KEYWORDS = listOf("sonicwave", "vibrate")
        private const val NO_STREAM_WARNING_TIMEOUT_MS = 3_000L
        private const val SETUP_DISTANCE_CONFIRM_SAMPLES = 2
        private const val DEMO_STREAM_RATE_HZ = 10
        private const val DISPLAY_THROTTLE_MS = 125L
        private const val RAW_LOG_PUBLISH_INTERVAL_MS = 200L
        private const val TEST_SESSION_PANEL_PUBLISH_INTERVAL_MS = 200L
        private const val CAPABILITY_PROBE_INITIAL_DELAY_MS = 250L
        private const val CAPABILITY_PROBE_RETRY_DELAY_MS = 300L
        private const val CAPABILITY_PROBE_RETRY_TIMEOUT_MS = 2_000L
        private const val MEASUREMENT_CONSUME_LOG_INTERVAL = 50L
        private const val MAX_RAW_LOG_LINES = 200
        private const val TELEMETRY_WINDOW_MS = 20_000L
        private const val MOTION_SAMPLE_LOG_INTERVAL = 50
        private const val WAVE_FREQUENCY_MIN = 5
        private const val WAVE_FREQUENCY_MAX = 50
        private const val WAVE_INTENSITY_MIN = 0
        private const val WAVE_INTENSITY_MAX = 120
        private const val LIVE_WAVE_PARAM_SEND_DEBOUNCE_MS = 300L
        private const val PENDING_WAVE_TRUTH_REFRESH_ATTEMPTS = 4
        private const val PENDING_WAVE_TRUTH_REFRESH_INTERVAL_MS = 250L
    }
}
