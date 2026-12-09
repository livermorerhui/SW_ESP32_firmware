#pragma once
#include <Arduino.h>
#include <driver/i2s.h>
#include "core/EventBus.h"
#include "core/CommandBus.h"
#include "core/WaveControl.h"
#include "config/GlobalConfig.h"

class WaveModule : public WaveControl {
public:
  enum class CueRequestResult : uint8_t {
    ACCEPTED = 0,
    DUPLICATE,
    BUSY_WAVE,
    BUSY_CUE,
    INVALID,
  };

  struct DebugState {
    float displayFreqHz = 0.0f;
    uint32_t targetPhaseInc = 0;
    int targetIntensity = 0;
    bool runRequested = false;
    bool runState = false;
  };

  // Initialize LUT + I2S + worker task.
  void begin(EventBus* eventBus = nullptr);

  // Unified parameter interface for protocol / state machine caller.
  void setParams(float hz, int inten);

  // Runtime control should be driven by SystemStateMachine only.
  void start();
  void stopSoft();
  bool isRunning() const;
  bool isOutputActive() const override;
  CueRequestResult requestCue(AudioCueId id,
                              uint32_t transportSessionId,
                              uint16_t connectionId,
                              bool connectionIdKnown);
  // Invalidate any cue retained from a retired BLE session before the next
  // session is allowed to request its own CONNECT cue.
  void resetCuesForNewSession(uint32_t transportSessionId);
  void getDebugState(DebugState& out);
  // Read-only snapshot used by firmware-side test summaries.
  void getSummaryParams(float& hz, int& intensity, float& intensityNormalized) override;

  // Used by the legacy F/I/E command path (WaveCommandService).
  void setFreq(float hz);        // 0..50
  void setIntensity(int inten);  // 0..120

private:
  // Output enable is owned by start()/stopSoft(); only SystemStateMachine
  // decides when those run.
  void setEnable(bool en);
  enum class RampState : uint8_t { IDLE, RAMP_UP, RAMP_DOWN, RAMP_FREQ };

  // Snapshot of the control fields written by other tasks under mux.
  struct AudioTargets {
    uint32_t phaseInc = 0;
    int intensity = 0;
    bool runRequested = false;
    uint32_t startSequence = 0;
    uint32_t startRequestedAtMs = 0;
  };

  // State owned by the I2S_Audio task only; never touched by other tasks.
  struct AudioTaskState {
    uint32_t phaseAcc = 0;
    uint32_t currentPhaseInc = 0;
    float currentAmplitude = 0.0f;
    bool i2sActive = false;
    bool lastRunState = false;
    RampState lastLoggedAmpState = RampState::IDLE;
    bool freqRampLogged = false;
    uint32_t lastRampUpdateMs = 0;
    uint32_t observedStartSequence = 0;
    uint32_t activeStartSequence = 0;
    uint32_t activeStartRequestedAtMs = 0;
    uint32_t activeI2sStartedAtMs = 0;
    uint32_t activeFirstEmitAtMs = 0;
    bool startupPending = false;
    bool startupFirstEmitLogged = false;
    bool startupRampCompleteLogged = false;
    uint32_t writeErrorCount = 0;
    uint32_t shortWriteCount = 0;
    uint32_t slowWriteCount = 0;
    bool cueActive = false;
    AudioCueId cueId = AudioCueId::CONNECT;
    uint32_t cueSampleIndex = 0;
    uint32_t cuePhaseAcc = 0;
    uint32_t cueTotalSamples = 0;
  };

  static void taskThunk(void* arg);
  // One I2S block per iteration: cue, silence or wave. The helpers below are
  // the steps of that loop, in order; they only run on the I2S_Audio task.
  void audioTask();
  AudioTargets readAudioTargets();
  void setAudioRunState(AudioTaskState& state, bool running);
  void finishCue(AudioTaskState& state, bool complete, bool failed);
  void playCueBlock(AudioTaskState& state, int16_t* buffer, size_t bufferBytes);
  bool acceptPendingCue(AudioTaskState& state, bool runRequested);
  void trackStartupRequest(AudioTaskState& state, const AudioTargets& targets);
  void advanceRamps(AudioTaskState& state, const AudioTargets& targets,
                    float target_amplitude, uint32_t now);
  void startI2sIfNeeded(AudioTaskState& state, const AudioTargets& targets,
                        float target_amplitude, bool should_emit, uint32_t now);
  void writeSilenceBlock(AudioTaskState& state, bool runRequested,
                         int16_t* buffer, size_t bufferBytes);
  void emitWaveBlock(AudioTaskState& state, const AudioTargets& targets,
                     float target_amplitude, int16_t* buffer, size_t bufferBytes);

  void initLut();
  void initI2S();
  void publishWaveOutputEvent(bool active);
  static const char* cueRequestResultName(CueRequestResult result);
  static uint32_t phaseIncrementFromHz(float hz);
  static float phaseIncrementToHz(uint32_t phaseInc);
  static float intensityToAmplitude(int intensity);
  static float clampUnit(float value);

private:
  portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  volatile uint32_t target_phase_inc = 0;
  volatile int      target_intensity = 0;
  volatile bool     run_requested    = false;
  volatile bool     run_state        = false;
  volatile float    display_freq     = 0.0f;
  volatile uint32_t output_start_sequence = 0;
  volatile uint32_t output_start_requested_at_ms = 0;
  volatile bool cue_pending = false;
  volatile AudioCueId cue_pending_id = AudioCueId::CONNECT;
  volatile uint32_t cue_pending_session_id = 0;
  volatile uint16_t cue_pending_conn_id = 0;
  volatile bool cue_pending_conn_id_known = false;
  volatile bool cue_playing = false;
  volatile AudioCueId cue_playing_id = AudioCueId::CONNECT;
  volatile uint32_t cue_playing_session_id = 0;
  volatile bool cue_preempt_requested = false;
  uint32_t last_connect_cue_session_id = 0;
  uint32_t last_disconnect_cue_session_id = 0;
  volatile uint32_t wave_stop_sequence = 0;
  EventBus* event_bus                = nullptr;

  static const int16_t MAX_AMPLITUDE = 8826;
  int16_t sine_lut[256]{};
};
