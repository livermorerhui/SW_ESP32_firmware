#include "WaveModule.h"
#include "core/LogMarkers.h"
#include "core/HumanReadableLog.h"
#include "core/VerboseSerial.h"
#include <math.h>
#include "esp_task_wdt.h"

static void wdtInitIfNeeded() {
#if ENABLE_WDT
  esp_task_wdt_init(WDT_TIMEOUT_S, true);
#endif
}

namespace {

constexpr double kPhaseAccumulatorScale = 4294967296.0;
constexpr float kAmplitudeEpsilon = 0.0005f;
constexpr uint32_t kWaveWriteSlowWarnMs = 25UL;
constexpr uint32_t kCueEnvelopeMs = 8UL;
constexpr uint32_t kCueGapMs = 20UL;

struct CueTone {
  float frequencyHz;
  uint32_t durationMs;
};

struct CueDefinition {
  CueTone first;
  CueTone second;
};

CueDefinition cueDefinition(AudioCueId id) {
  if (id == AudioCueId::DISCONNECT) {
    return {{440.0f, 100UL}, {330.0f, 160UL}};
  }
  return {{660.0f, 90UL}, {880.0f, 140UL}};
}

const char* cueDisplayName(AudioCueId id) {
  return id == AudioCueId::DISCONNECT ? "断开连接提示音" : "连接成功提示音";
}

uint32_t cueDurationSamples(const CueDefinition& cue) {
  return ((cue.first.durationMs + kCueGapMs + cue.second.durationMs) * SAMPLE_RATE) / 1000UL;
}

uint32_t cueToneLengthSamples(const CueTone& tone) {
  return (tone.durationMs * SAMPLE_RATE) / 1000UL;
}

float cueEnvelope(uint32_t sampleInTone, uint32_t toneSamples) {
  const uint32_t envelopeSamples = (kCueEnvelopeMs * SAMPLE_RATE) / 1000UL;
  if (toneSamples == 0 || envelopeSamples == 0) return 1.0f;

  float envelope = 1.0f;
  if (sampleInTone < envelopeSamples) {
    envelope = static_cast<float>(sampleInTone) /
               static_cast<float>(envelopeSamples);
  }
  const uint32_t remaining = toneSamples - sampleInTone;
  if (remaining < envelopeSamples) {
    const float release = static_cast<float>(remaining) /
                          static_cast<float>(envelopeSamples);
    if (release < envelope) envelope = release;
  }
  if (envelope < 0.0f) return 0.0f;
  if (envelope > 1.0f) return 1.0f;
  return envelope;
}

uint32_t cuePhaseIncrementFromHz(float hz) {
  return static_cast<uint32_t>((hz * kPhaseAccumulatorScale) / SAMPLE_RATE);
}

bool cueSample(const CueDefinition& cue,
               uint32_t sampleIndex,
               uint32_t& phaseAccumulator,
               const int16_t* sineLut,
               int16_t& outSample) {
  const uint32_t firstSamples = cueToneLengthSamples(cue.first);
  const uint32_t gapSamples = (kCueGapMs * SAMPLE_RATE) / 1000UL;
  const uint32_t secondStart = firstSamples + gapSamples;
  const uint32_t totalSamples = secondStart + cueToneLengthSamples(cue.second);

  if (sampleIndex >= totalSamples) {
    outSample = 0;
    return false;
  }

  CueTone tone{};
  uint32_t sampleInTone = 0;
  if (sampleIndex < firstSamples) {
    tone = cue.first;
    sampleInTone = sampleIndex;
  } else if (sampleIndex < secondStart) {
    outSample = 0;
    return true;
  } else {
    tone = cue.second;
    sampleInTone = sampleIndex - secondStart;
  }

  phaseAccumulator += cuePhaseIncrementFromHz(tone.frequencyHz);
  const uint8_t lutIndex = static_cast<uint8_t>(phaseAccumulator >> 24);
  const float envelope = cueEnvelope(sampleInTone, cueToneLengthSamples(tone));
  const int32_t scaled = static_cast<int32_t>(lroundf(
      static_cast<float>(sineLut[lutIndex]) * envelope));
  outSample = static_cast<int16_t>(scaled);
  return true;
}

const char* waveCommFormatName() {
  return "I2S";
}

float amplitudeStepPerTick(bool rampUp) {
#if DIAG_DISABLE_WAVE_RAMP
  return 1.0f;
#else
  const uint32_t rampTimeMs = rampUp ? RAMP_START_TIME_MS : RAMP_STOP_TIME_MS;
  if (rampTimeMs == 0 || RAMP_UPDATE_INTERVAL_MS == 0) {
    return 1.0f;
  }

  const float step =
      static_cast<float>(RAMP_UPDATE_INTERVAL_MS) / static_cast<float>(rampTimeMs);
  return (step > 1.0f) ? 1.0f : step;
#endif
}

uint32_t frequencyStepPerTick() {
#if DIAG_DISABLE_WAVE_RAMP
  return UINT32_MAX;
#else
  const uint32_t step =
      static_cast<uint32_t>((RAMP_FREQ_STEP_HZ * kPhaseAccumulatorScale) / SAMPLE_RATE);
  return (step == 0) ? 1U : step;
#endif
}

}  // namespace

void WaveModule::initLut() {
  for (int i = 0; i < 256; i++) {
    sine_lut[i] = (int16_t)(sin(i * 2.0 * PI / 256.0) * MAX_AMPLITUDE);
  }
}

void WaveModule::initI2S() {
  i2s_config_t i2s_config = {};
  i2s_config.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  i2s_config.sample_rate = SAMPLE_RATE;
  i2s_config.bits_per_sample = (i2s_bits_per_sample_t)WAVE_I2S_SAMPLE_BITS;
  i2s_config.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  i2s_config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  i2s_config.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  i2s_config.dma_buf_count = 4;
  i2s_config.dma_buf_len = BUFFER_LEN;
  i2s_config.use_apll = false;
  i2s_config.tx_desc_auto_clear = true;

  i2s_pin_config_t pin_config = {};
  pin_config.bck_io_num = I2S_BCLK_PIN;
  pin_config.ws_io_num = I2S_LRCK_PIN;
  pin_config.data_out_num = I2S_DOUT_PIN;
  pin_config.data_in_num = I2S_PIN_NO_CHANGE;
#ifdef ESP_IDF_VERSION_MAJOR
  pin_config.mck_io_num = I2S_PIN_NO_CHANGE;
#endif

  const esp_err_t installErr = i2s_driver_install(I2S_PORT, &i2s_config, 0, NULL);
  const esp_err_t pinErr = i2s_set_pin(I2S_PORT, &pin_config);
  const esp_err_t clkErr = i2s_set_clk(I2S_PORT,
                                       SAMPLE_RATE,
                                       (i2s_bits_per_sample_t)WAVE_I2S_SAMPLE_BITS,
                                       I2S_CHANNEL_STEREO);
  const esp_err_t zeroErr = i2s_zero_dma_buffer(I2S_PORT);

  SW_VERBOSE_SERIAL_PRINTF("[I2S] sample_rate=%d bits=%d stereo=LR format=%s\n",
                SAMPLE_RATE,
                WAVE_I2S_SAMPLE_BITS,
                waveCommFormatName());
  SW_VERBOSE_SERIAL_PRINTF(
      "[LAYER:OUTPUT_DRIVER] init driver_install=%d set_pin=%d set_clk=%d zero_dma=%d port=%d bclk=%d lrck=%d dout=%d\n",
      static_cast<int>(installErr),
      static_cast<int>(pinErr),
      static_cast<int>(clkErr),
      static_cast<int>(zeroErr),
      static_cast<int>(I2S_PORT),
      I2S_BCLK_PIN,
      I2S_LRCK_PIN,
      I2S_DOUT_PIN);
  SW_VERBOSE_SERIAL_PRINTF(
      "[LAYER:MEASUREMENT_POINT] output_interface=I2S digital_point=GPIO%d expected_signal=serial_digital_stream analog_sine_requires_downstream_dac_or_amp=1\n",
      I2S_DOUT_PIN);
}

uint32_t WaveModule::phaseIncrementFromHz(float hz) {
  return static_cast<uint32_t>((hz * kPhaseAccumulatorScale) / SAMPLE_RATE);
}

float WaveModule::phaseIncrementToHz(uint32_t phaseInc) {
  return static_cast<float>((static_cast<double>(phaseInc) * SAMPLE_RATE) /
                            kPhaseAccumulatorScale);
}

float WaveModule::intensityToAmplitude(int intensity) {
  if (intensity < 0) intensity = 0;
  if (intensity > WAVE_INTENSITY_MAX) intensity = WAVE_INTENSITY_MAX;
  return static_cast<float>(intensity) / static_cast<float>(WAVE_INTENSITY_MAX);
}

float WaveModule::clampUnit(float value) {
  if (value < 0.0f) return 0.0f;
  if (value > 1.0f) return 1.0f;
  return value;
}

const char* WaveModule::cueRequestResultName(CueRequestResult result) {
  switch (result) {
    case CueRequestResult::ACCEPTED: return "ACCEPTED";
    case CueRequestResult::DUPLICATE: return "DUPLICATE";
    case CueRequestResult::BUSY_WAVE: return "BUSY_WAVE";
    case CueRequestResult::BUSY_CUE: return "BUSY_CUE";
    case CueRequestResult::INVALID: return "INVALID";
  }
  return "INVALID";
}

void WaveModule::begin(EventBus* eventBus) {
  event_bus = eventBus;
  initLut();
  initI2S();
  wdtInitIfNeeded();

#if DIAG_DISABLE_WAVE_RAMP
  SW_VERBOSE_SERIAL_PRINTLN("[DIAG] Wave startup ramp disabled");
#endif

  // Default to STOP state. Phase accumulator lives in task context and is
  // intentionally not reset on start/stop to keep waveform phase continuous.
  portENTER_CRITICAL(&mux);
  target_phase_inc = 0;
  target_intensity = 0;
  run_requested = false;
  run_state = false;
  display_freq = 0.0f;
  cue_pending = false;
  cue_pending_id = AudioCueId::CONNECT;
  cue_pending_session_id = 0;
  cue_pending_conn_id = 0;
  cue_pending_conn_id_known = false;
  cue_playing = false;
  cue_playing_id = AudioCueId::CONNECT;
  cue_playing_session_id = 0;
  cue_preempt_requested = false;
  portEXIT_CRITICAL(&mux);

  last_connect_cue_session_id = 0;
  last_disconnect_cue_session_id = 0;
  i2s_stop(I2S_PORT);
  xTaskCreatePinnedToCore(taskThunk, "I2S_Audio", 4096, this, 4, NULL, 1);
  SW_VERBOSE_SERIAL_PRINTLN("[OK] WaveModule started");
  HumanReadableLog::measurement("波形输出模块已准备");
}

WaveModule::CueRequestResult WaveModule::requestCue(AudioCueId id,
                                                    uint32_t transportSessionId,
                                                    uint16_t connectionId,
                                                    bool connectionIdKnown) {
  if (id != AudioCueId::CONNECT && id != AudioCueId::DISCONNECT) {
    return CueRequestResult::INVALID;
  }

  portENTER_CRITICAL(&mux);
  const bool duplicate = id == AudioCueId::CONNECT
      ? (transportSessionId != 0 && transportSessionId == last_connect_cue_session_id)
      : (transportSessionId != 0 && transportSessionId == last_disconnect_cue_session_id);
  if (duplicate) {
    portEXIT_CRITICAL(&mux);
    SW_VERBOSE_SERIAL_PRINTF("[CUE] request id=%s result=%s session_id=%lu\n",
                             audioCueIdName(id),
                             cueRequestResultName(CueRequestResult::DUPLICATE),
                             static_cast<unsigned long>(transportSessionId));
    HumanReadableLog::cueRequested(cueDisplayName(id), "已忽略（本次连接已播放）");
    return CueRequestResult::DUPLICATE;
  }

  // A previous WAVE may still be in its stop ramp after BLE reconnects. It
  // is safe to queue CONNECT in that state; audioTask will start it only once
  // the WAVE amplitude is zero and I2S has stopped. A requested/running WAVE
  // still rejects a new CONNECT cue.
  const bool waveBusy = run_requested;
  if (id == AudioCueId::CONNECT && waveBusy) {
    portEXIT_CRITICAL(&mux);
    SW_VERBOSE_SERIAL_PRINTF("[CUE] request id=%s result=%s session_id=%lu\n",
                             audioCueIdName(id),
                             cueRequestResultName(CueRequestResult::BUSY_WAVE),
                             static_cast<unsigned long>(transportSessionId));
    HumanReadableLog::cueRequested(cueDisplayName(id), "暂不播放（律动正在输出）");
    return CueRequestResult::BUSY_WAVE;
  }

  if (cue_pending || cue_playing) {
    const bool oldDisconnectCue =
        (cue_playing && cue_playing_id == AudioCueId::DISCONNECT &&
         (transportSessionId == 0 || cue_playing_session_id != transportSessionId)) ||
        (cue_pending && cue_pending_id == AudioCueId::DISCONNECT &&
         (transportSessionId == 0 || cue_pending_session_id != transportSessionId));
    if (id == AudioCueId::CONNECT && oldDisconnectCue) {
      // A new BLE session owns the next CONNECT cue. If the previous session's
      // DISCONNECT cue is still draining, preempt it at the next buffer
      // boundary instead of losing the new-session CONNECT cue to BUSY_CUE.
      cue_pending = true;
      cue_pending_id = id;
      cue_pending_session_id = transportSessionId;
      cue_pending_conn_id = connectionId;
      cue_pending_conn_id_known = connectionIdKnown;
      cue_preempt_requested = cue_playing && cue_playing_id == AudioCueId::DISCONNECT;
      last_connect_cue_session_id = transportSessionId;
      portEXIT_CRITICAL(&mux);
      SW_VERBOSE_SERIAL_PRINTF("[CUE] request id=%s result=%s session_id=%lu priority=new_session\n",
                               audioCueIdName(id),
                               cueRequestResultName(CueRequestResult::ACCEPTED),
                               static_cast<unsigned long>(transportSessionId));
      HumanReadableLog::cueRequested(cueDisplayName(id), "已接受（新连接优先）");
      return CueRequestResult::ACCEPTED;
    }
    if (id == AudioCueId::DISCONNECT &&
        ((cue_playing && cue_playing_id == AudioCueId::CONNECT) ||
         (cue_pending && cue_pending_id == AudioCueId::CONNECT))) {
      // A disconnect has priority over a still-playing connect cue. The
      // audio task will stop at the next buffer boundary and play the
      // disconnect cue after WAVE has become silent.
      cue_pending = true;
      cue_pending_id = id;
      cue_pending_session_id = transportSessionId;
      cue_pending_conn_id = connectionId;
      cue_pending_conn_id_known = connectionIdKnown;
      cue_preempt_requested = cue_playing && cue_playing_id == AudioCueId::CONNECT;
      last_disconnect_cue_session_id = transportSessionId;
      portEXIT_CRITICAL(&mux);
      SW_VERBOSE_SERIAL_PRINTF("[CUE] request id=%s result=%s session_id=%lu priority=1\n",
                               audioCueIdName(id),
                               cueRequestResultName(CueRequestResult::ACCEPTED),
                               static_cast<unsigned long>(transportSessionId));
      HumanReadableLog::cueRequested(cueDisplayName(id), "已接受");
      return CueRequestResult::ACCEPTED;
    }
    portEXIT_CRITICAL(&mux);
    SW_VERBOSE_SERIAL_PRINTF("[CUE] request id=%s result=%s session_id=%lu\n",
                             audioCueIdName(id),
                             cueRequestResultName(CueRequestResult::BUSY_CUE),
                             static_cast<unsigned long>(transportSessionId));
    HumanReadableLog::cueRequested(cueDisplayName(id), "暂不播放（已有提示音）");
    return CueRequestResult::BUSY_CUE;
  }

  cue_pending = true;
  cue_pending_id = id;
  cue_pending_session_id = transportSessionId;
  cue_pending_conn_id = connectionId;
  cue_pending_conn_id_known = connectionIdKnown;
  if (id == AudioCueId::CONNECT) {
    last_connect_cue_session_id = transportSessionId;
  } else {
    last_disconnect_cue_session_id = transportSessionId;
  }
  portEXIT_CRITICAL(&mux);

  SW_VERBOSE_SERIAL_PRINTF("[CUE] request id=%s result=%s session_id=%lu\n",
                           audioCueIdName(id),
                           cueRequestResultName(CueRequestResult::ACCEPTED),
                           static_cast<unsigned long>(transportSessionId));
  HumanReadableLog::cueRequested(cueDisplayName(id), "已接受");
  return CueRequestResult::ACCEPTED;
}

void WaveModule::resetCuesForNewSession(uint32_t transportSessionId) {
  bool cancelledPending = false;
  bool preemptedActive = false;

  portENTER_CRITICAL(&mux);
  cancelledPending = cue_pending;
  cue_pending = false;
  cue_pending_session_id = 0;
  cue_pending_conn_id = 0;
  cue_pending_conn_id_known = false;
  if (cue_playing) {
    cue_preempt_requested = true;
    preemptedActive = true;
  }
  portEXIT_CRITICAL(&mux);

  if (cancelledPending || preemptedActive) {
    SW_VERBOSE_SERIAL_PRINTF(
        "[CUE] event=session_reset new_session=%lu pending_cancelled=%d active_preempt=%d\n",
        static_cast<unsigned long>(transportSessionId),
        cancelledPending ? 1 : 0,
        preemptedActive ? 1 : 0);
  }
}

void WaveModule::setParams(float hz, int inten) {
  setFreq(hz);
  setIntensity(inten);

  DebugState debug{};
  getDebugState(debug);
  SW_VERBOSE_SERIAL_PRINTF(
      "[LAYER:ACTUATOR] owner=WaveModule::setParams freq_hz=%.2f intensity=%d display_freq_hz=%.2f target_phase_inc=%lu target_intensity=%d run_requested=%d run_state=%d\n",
      hz,
      inten,
      debug.displayFreqHz,
      static_cast<unsigned long>(debug.targetPhaseInc),
      debug.targetIntensity,
      debug.runRequested ? 1 : 0,
      debug.runState ? 1 : 0);
  HumanReadableLog::waveParameters(debug.displayFreqHz, debug.targetIntensity, "参数已应用");
}

void WaveModule::start() {
  float hz;
  int intensity;

  portENTER_CRITICAL(&mux);
  hz = display_freq;
  intensity = target_intensity;
  portEXIT_CRITICAL(&mux);

  SW_VERBOSE_SERIAL_PRINTF("%s [WAVE] start freq=%.2f intensity=%d\n", LogMarker::kWave, hz, intensity);
  HumanReadableLog::waveStarted(hz, intensity);
  SW_VERBOSE_SERIAL_PRINTF(
      "[LAYER:ACTUATOR] owner=WaveModule::start action=setEnable(true) freq_hz=%.2f intensity=%d\n",
      hz,
      intensity);
  setEnable(true);
}

void WaveModule::stopSoft() {
  bool wasRequested = false;

  portENTER_CRITICAL(&mux);
  wasRequested = run_requested;
  run_requested = false;
  portEXIT_CRITICAL(&mux);

  if (wasRequested) {
    SW_VERBOSE_SERIAL_PRINTF("%s [WAVE] stop requested\n", LogMarker::kWave);
    HumanReadableLog::waveStopped("收到停止请求");
    SW_VERBOSE_SERIAL_PRINTLN("[LAYER:ACTUATOR] owner=WaveModule::stopSoft action=setEnable(false)");
  }
}

bool WaveModule::isRunning() const {
  return run_state;
}

bool WaveModule::isOutputActive() const {
  return run_state;
}

void WaveModule::getDebugState(DebugState& out) {
  portENTER_CRITICAL(&mux);
  out.displayFreqHz = display_freq;
  out.targetPhaseInc = target_phase_inc;
  out.targetIntensity = target_intensity;
  out.runRequested = run_requested;
  out.runState = run_state;
  portEXIT_CRITICAL(&mux);
}

void WaveModule::getSummaryParams(float& hz, int& intensity, float& intensityNormalized) {
  portENTER_CRITICAL(&mux);
  hz = display_freq;
  intensity = target_intensity;
  portEXIT_CRITICAL(&mux);

  intensityNormalized = intensityToAmplitude(intensity);
}

void WaveModule::publishWaveOutputEvent(bool active) {
  if (!event_bus) return;

  Event event{};
  event.type = EventType::WAVE_OUTPUT;
  event.waveOutputActive = active;
  event.ts_ms = millis();
  event_bus->publish(event);
}

void WaveModule::setEnable(bool en) {
  bool changed = false;
  const uint32_t now = millis();
  portENTER_CRITICAL(&mux);
  changed = (run_requested != en);
  run_requested = en;
  if (changed && en) {
    output_start_sequence += 1;
    output_start_requested_at_ms = now;
  }
  portEXIT_CRITICAL(&mux);

  if (changed) {
    DebugState debug{};
    getDebugState(debug);
    SW_VERBOSE_SERIAL_PRINTF(
        "[LAYER:ACTUATOR] owner=WaveModule::setEnable run_requested=%d display_freq_hz=%.2f target_phase_inc=%lu target_intensity=%d run_state=%d\n",
        debug.runRequested ? 1 : 0,
        debug.displayFreqHz,
        static_cast<unsigned long>(debug.targetPhaseInc),
        debug.targetIntensity,
        debug.runState ? 1 : 0);
  }
}

void WaveModule::setFreq(float new_freq) {
  if (new_freq < 0) new_freq = 0;
  if (new_freq > 50.0f) new_freq = 50.0f;

  uint32_t new_inc = phaseIncrementFromHz(new_freq);

  portENTER_CRITICAL(&mux);
  target_phase_inc = new_inc;
  display_freq = new_freq;
  portEXIT_CRITICAL(&mux);
}

void WaveModule::setIntensity(int new_intensity) {
  if (new_intensity < 0) new_intensity = 0;
  if (new_intensity > WAVE_INTENSITY_MAX) new_intensity = WAVE_INTENSITY_MAX;

  portENTER_CRITICAL(&mux);
  target_intensity = new_intensity;
  portEXIT_CRITICAL(&mux);
}

void WaveModule::taskThunk(void* arg) {
  static_cast<WaveModule*>(arg)->audioTask();
}

void WaveModule::audioTask() {
#if ENABLE_WDT
  esp_task_wdt_add(NULL);
#endif

  int16_t audio_buffer[BUFFER_LEN * 2];
  AudioTaskState state{};
  state.lastRampUpdateMs = millis();

  while (true) {
#if ENABLE_WDT
    esp_task_wdt_reset();
#endif

    const AudioTargets targets = readAudioTargets();

    // CUE shares this task and I2S writer with WAVE. While a cue is active,
    // the normal WAVE path is paused for this iteration; a WAVE start request
    // remains latched and is picked up after the cue has finished.
    if (state.cueActive) {
      playCueBlock(state, audio_buffer, sizeof(audio_buffer));
      continue;
    }
    if (acceptPendingCue(state, targets.runRequested)) continue;

    trackStartupRequest(state, targets);

    const float target_amplitude =
        targets.runRequested ? intensityToAmplitude(targets.intensity) : 0.0f;
    const uint32_t now = millis();
    advanceRamps(state, targets, target_amplitude, now);

    const bool should_emit =
        state.currentAmplitude > kAmplitudeEpsilon && state.currentPhaseInc > 0;
    startI2sIfNeeded(state, targets, target_amplitude, should_emit, now);

    if (!state.i2sActive) {
      setAudioRunState(state, false);
      vTaskDelay(pdMS_TO_TICKS(RAMP_UPDATE_INTERVAL_MS == 0 ? 1 : RAMP_UPDATE_INTERVAL_MS));
      continue;
    }

    if (!should_emit) {
      writeSilenceBlock(state, targets.runRequested, audio_buffer, sizeof(audio_buffer));
      continue;
    }

    emitWaveBlock(state, targets, target_amplitude, audio_buffer, sizeof(audio_buffer));
  }
}

WaveModule::AudioTargets WaveModule::readAudioTargets() {
  AudioTargets out{};
  portENTER_CRITICAL(&mux);
  out.phaseInc = target_phase_inc;
  out.intensity = target_intensity;
  out.runRequested = run_requested;
  out.startSequence = output_start_sequence;
  out.startRequestedAtMs = output_start_requested_at_ms;
  portEXIT_CRITICAL(&mux);
  return out;
}

void WaveModule::setAudioRunState(AudioTaskState& state, bool running) {
  if (running == state.lastRunState) return;
  portENTER_CRITICAL(&mux);
  run_state = running;
  portEXIT_CRITICAL(&mux);
  state.lastRunState = running;
  publishWaveOutputEvent(running);
}

void WaveModule::finishCue(AudioTaskState& state, bool complete, bool failed) {
  const esp_err_t zeroErr = i2s_zero_dma_buffer(I2S_PORT);
  const esp_err_t stopErr = i2s_stop(I2S_PORT);
  state.i2sActive = false;
  const AudioCueId finishedId = state.cueId;
  state.cueActive = false;
  state.cueSampleIndex = 0;
  state.cuePhaseAcc = 0;
  state.cueTotalSamples = 0;
  // Ramps did not advance while the cue played; restart their clock so the
  // next WAVE soft-start does not jump by the cue's duration.
  state.lastRampUpdateMs = millis();
  portENTER_CRITICAL(&mux);
  cue_playing = false;
  cue_playing_id = AudioCueId::CONNECT;
  cue_playing_session_id = 0;
  cue_preempt_requested = false;
  portEXIT_CRITICAL(&mux);
  SW_VERBOSE_SERIAL_PRINTF(
      "[CUE] event=%s id=%s zero_dma=%d stop=%d\n",
      failed ? "failed" : (complete ? "complete" : "preempted"),
      audioCueIdName(finishedId),
      static_cast<int>(zeroErr),
      static_cast<int>(stopErr));
  if (failed) HumanReadableLog::cueFailed(cueDisplayName(finishedId));
  else if (complete) HumanReadableLog::cueCompleted(cueDisplayName(finishedId));
}

void WaveModule::playCueBlock(AudioTaskState& state, int16_t* buffer, size_t bufferBytes) {
  bool preemptRequested = false;
  portENTER_CRITICAL(&mux);
  preemptRequested = cue_preempt_requested;
  portEXIT_CRITICAL(&mux);

  const CueDefinition cue = cueDefinition(state.cueId);
  if (!state.i2sActive) {
    const esp_err_t zeroErr = i2s_zero_dma_buffer(I2S_PORT);
    const esp_err_t startErr = i2s_start(I2S_PORT);
    SW_VERBOSE_SERIAL_PRINTF(
        "[CUE] event=start id=%s zero_dma=%d start=%d samples=%lu\n",
        audioCueIdName(state.cueId),
        static_cast<int>(zeroErr),
        static_cast<int>(startErr),
        static_cast<unsigned long>(state.cueTotalSamples));
    if (startErr != ESP_OK) {
      finishCue(state, false, true);
      return;
    }
    HumanReadableLog::cueStarted(cueDisplayName(state.cueId));
    state.i2sActive = true;
  }

  for (int i = 0; i < BUFFER_LEN; ++i) {
    int16_t sample = 0;
    cueSample(cue, state.cueSampleIndex, state.cuePhaseAcc, sine_lut, sample);
    buffer[i * 2] = sample;
    buffer[i * 2 + 1] = sample;
    state.cueSampleIndex += 1;
  }

  size_t bytes_written = 0;
  const esp_err_t writeErr =
      i2s_write(I2S_PORT, buffer, bufferBytes, &bytes_written, portMAX_DELAY);
  const bool writeFailed = writeErr != ESP_OK || bytes_written != bufferBytes;
  if (writeFailed) {
    SW_VERBOSE_SERIAL_PRINTF(
        "[CUE] event=write_error id=%s err=%d bytes=%lu expected=%lu\n",
        audioCueIdName(state.cueId),
        static_cast<int>(writeErr),
        static_cast<unsigned long>(bytes_written),
        static_cast<unsigned long>(bufferBytes));
  }

  const bool complete = state.cueSampleIndex >= state.cueTotalSamples;
  if (complete || preemptRequested || writeFailed) {
    finishCue(state, complete && !writeFailed && !preemptRequested, writeFailed);
  }
}

bool WaveModule::acceptPendingCue(AudioTaskState& state, bool runRequested) {
  portENTER_CRITICAL(&mux);
  const bool pendingCue = cue_pending;
  const AudioCueId pendingCueId = cue_pending_id;
  // A CONNECT cue accepted while the device was idle must not be lost if a
  // WAVE:START command is processed before this audio task gets its next
  // turn.  The cue keeps priority while the output is silent; a pending
  // DISCONNECT cue still requires the normal stop request to be cleared.
  const bool cueMayStart = pendingCueId == AudioCueId::CONNECT || !runRequested;
  if (pendingCue && cueMayStart && !state.i2sActive &&
      state.currentAmplitude <= kAmplitudeEpsilon) {
    cue_pending = false;
    state.cueActive = true;
    state.cueId = pendingCueId;
    state.cueSampleIndex = 0;
    state.cuePhaseAcc = 0;
    state.cueTotalSamples = cueDurationSamples(cueDefinition(state.cueId));
    cue_playing = true;
    cue_playing_id = state.cueId;
    cue_playing_session_id = cue_pending_session_id;
    cue_preempt_requested = false;
  }
  portEXIT_CRITICAL(&mux);
  if (!state.cueActive) return false;
  SW_VERBOSE_SERIAL_PRINTF("[CUE] event=accepted id=%s samples=%lu\n",
                           audioCueIdName(state.cueId),
                           static_cast<unsigned long>(state.cueTotalSamples));
  return true;
}

void WaveModule::trackStartupRequest(AudioTaskState& state, const AudioTargets& targets) {
  if (targets.runRequested && targets.startSequence != state.observedStartSequence) {
    state.observedStartSequence = targets.startSequence;
    state.activeStartSequence = targets.startSequence;
    state.activeStartRequestedAtMs = targets.startRequestedAtMs;
    state.activeI2sStartedAtMs = 0;
    state.activeFirstEmitAtMs = 0;
    state.startupPending = true;
    state.startupFirstEmitLogged = false;
    state.startupRampCompleteLogged = false;
    SW_VERBOSE_SERIAL_PRINTF(
        "[WAVE_OUTPUT_STARTUP] event=request seq=%lu req_to_loop_ms=%lu target_phase_inc=%lu target_intensity=%d run_state=%d i2s_active=%d\n",
        static_cast<unsigned long>(state.activeStartSequence),
        static_cast<unsigned long>(millis() - state.activeStartRequestedAtMs),
        static_cast<unsigned long>(targets.phaseInc),
        targets.intensity,
        state.lastRunState ? 1 : 0,
        state.i2sActive ? 1 : 0);
  }

  if (!targets.runRequested && state.startupPending) {
    SW_VERBOSE_SERIAL_PRINTF(
        "[WAVE_OUTPUT_STARTUP] event=cancel seq=%lu elapsed_ms=%lu first_emit=%d ramp_complete=%d\n",
        static_cast<unsigned long>(state.activeStartSequence),
        static_cast<unsigned long>(millis() - state.activeStartRequestedAtMs),
        state.startupFirstEmitLogged ? 1 : 0,
        state.startupRampCompleteLogged ? 1 : 0);
    state.startupPending = false;
  }
}

void WaveModule::advanceRamps(AudioTaskState& state,
                              const AudioTargets& targets,
                              float target_amplitude,
                              uint32_t now) {
  const bool req_run = targets.runRequested;
  const uint32_t target_phase_inc = targets.phaseInc;

  uint32_t ramp_ticks = 0;
  if (RAMP_UPDATE_INTERVAL_MS == 0) {
    ramp_ticks = 1;
    state.lastRampUpdateMs = now;
  } else {
    const uint32_t elapsed_ms = now - state.lastRampUpdateMs;
    ramp_ticks = elapsed_ms / RAMP_UPDATE_INTERVAL_MS;
    if (ramp_ticks > 0) {
      state.lastRampUpdateMs += ramp_ticks * RAMP_UPDATE_INTERVAL_MS;
    }
  }

  const bool start_pending = req_run &&
      target_amplitude > kAmplitudeEpsilon &&
      target_phase_inc > 0 &&
      !state.i2sActive &&
      state.currentAmplitude <= kAmplitudeEpsilon;
  if (start_pending && ramp_ticks == 0) {
    ramp_ticks = 1;
    state.lastRampUpdateMs = now;
  }

  if (!req_run && state.currentAmplitude <= kAmplitudeEpsilon && !state.i2sActive) {
    state.currentPhaseInc = target_phase_inc;
    if (state.freqRampLogged) {
      SW_VERBOSE_SERIAL_PRINTF("%s [WAVE] freq ramp complete freq=%.2f\n",
                    LogMarker::kWave,
                    phaseIncrementToHz(state.currentPhaseInc));
      state.freqRampLogged = false;
    }
  }

  const bool amp_ramp_up =
      target_amplitude > (state.currentAmplitude + kAmplitudeEpsilon);
  const bool amp_ramp_down =
      state.currentAmplitude > (target_amplitude + kAmplitudeEpsilon);

  if (amp_ramp_up) {
    if (state.lastLoggedAmpState != RampState::RAMP_UP) {
      SW_VERBOSE_SERIAL_PRINTF("%s [WAVE] ramp start target_amp=%.3f state=RAMP_UP\n",
                    LogMarker::kWave,
                    target_amplitude);
      state.lastLoggedAmpState = RampState::RAMP_UP;
    }
  } else if (amp_ramp_down) {
    if (state.lastLoggedAmpState != RampState::RAMP_DOWN) {
      if (!req_run && target_amplitude <= kAmplitudeEpsilon) {
        SW_VERBOSE_SERIAL_PRINTF("%s [WAVE] ramp stop\n", LogMarker::kWave);
      } else {
        SW_VERBOSE_SERIAL_PRINTF("%s [WAVE] ramp start target_amp=%.3f state=RAMP_DOWN\n",
                      LogMarker::kWave,
                      target_amplitude);
      }
      state.lastLoggedAmpState = RampState::RAMP_DOWN;
    }
  } else if (state.lastLoggedAmpState != RampState::IDLE) {
    SW_VERBOSE_SERIAL_PRINTF("%s [WAVE] ramp complete amp=%.3f\n",
                  LogMarker::kWave,
                  clampUnit(state.currentAmplitude));
    state.lastLoggedAmpState = RampState::IDLE;
  }

  const bool freq_ramp_needed =
      (target_phase_inc != state.currentPhaseInc) && (req_run || state.i2sActive);
  if (freq_ramp_needed && !state.freqRampLogged) {
    SW_VERBOSE_SERIAL_PRINTF("%s [WAVE] freq ramp start current=%.2f target=%.2f\n",
                  LogMarker::kWave,
                  phaseIncrementToHz(state.currentPhaseInc),
                  phaseIncrementToHz(target_phase_inc));
    state.freqRampLogged = true;
  } else if (!freq_ramp_needed && state.freqRampLogged) {
    SW_VERBOSE_SERIAL_PRINTF("%s [WAVE] freq ramp complete freq=%.2f\n",
                  LogMarker::kWave,
                  phaseIncrementToHz(state.currentPhaseInc));
    state.freqRampLogged = false;
  }

  const float amp_step_up = amplitudeStepPerTick(true);
  const float amp_step_down = amplitudeStepPerTick(false);
  const uint32_t freq_step = frequencyStepPerTick();

  for (uint32_t tick = 0; tick < ramp_ticks; ++tick) {
    if (state.currentAmplitude < target_amplitude) {
      state.currentAmplitude += amp_step_up;
      if (state.currentAmplitude > target_amplitude) {
        state.currentAmplitude = target_amplitude;
      }
    } else if (state.currentAmplitude > target_amplitude) {
      state.currentAmplitude -= amp_step_down;
      if (state.currentAmplitude < target_amplitude) {
        state.currentAmplitude = target_amplitude;
      }
    }

    if (state.currentPhaseInc < target_phase_inc) {
      const uint32_t delta = target_phase_inc - state.currentPhaseInc;
      state.currentPhaseInc += (delta > freq_step) ? freq_step : delta;
    } else if (state.currentPhaseInc > target_phase_inc) {
      const uint32_t delta = state.currentPhaseInc - target_phase_inc;
      state.currentPhaseInc -= (delta > freq_step) ? freq_step : delta;
    }
  }
}

void WaveModule::startI2sIfNeeded(AudioTaskState& state,
                                  const AudioTargets& targets,
                                  float target_amplitude,
                                  bool should_emit,
                                  uint32_t now) {
  const bool should_start_i2s =
      !state.i2sActive &&
      ((targets.runRequested && target_amplitude > kAmplitudeEpsilon && targets.phaseInc > 0) ||
       should_emit);
  if (!should_start_i2s) return;

  const esp_err_t zeroErr = i2s_zero_dma_buffer(I2S_PORT);
  const esp_err_t startErr = i2s_start(I2S_PORT);
  SW_VERBOSE_SERIAL_PRINTF(
      "[LAYER:OUTPUT_DRIVER] action=i2s_start zero_dma=%d start=%d req_run=%d target_phase_inc=%lu target_intensity=%d target_amplitude=%.4f\n",
      static_cast<int>(zeroErr),
      static_cast<int>(startErr),
      targets.runRequested ? 1 : 0,
      static_cast<unsigned long>(targets.phaseInc),
      targets.intensity,
      target_amplitude);
  if (state.startupPending) {
    state.activeI2sStartedAtMs = now;
    SW_VERBOSE_SERIAL_PRINTF(
        "[WAVE_OUTPUT_STARTUP] event=i2s_start seq=%lu req_to_i2s_ms=%lu zero_dma=%d start=%d target_amplitude=%.4f\n",
        static_cast<unsigned long>(state.activeStartSequence),
        static_cast<unsigned long>(now - state.activeStartRequestedAtMs),
        static_cast<int>(zeroErr),
        static_cast<int>(startErr),
        target_amplitude);
  }
  state.i2sActive = true;
}

void WaveModule::writeSilenceBlock(AudioTaskState& state,
                                   bool runRequested,
                                   int16_t* buffer,
                                   size_t bufferBytes) {
  memset(buffer, 0, bufferBytes);
  size_t bytes_written = 0;
  const esp_err_t writeErr =
      i2s_write(I2S_PORT, buffer, bufferBytes, &bytes_written, portMAX_DELAY);
  if (writeErr != ESP_OK) {
    state.writeErrorCount += 1;
    SW_VERBOSE_SERIAL_PRINTF(
        "[WAVE_OUTPUT_WRITE] event=error phase=zero err=%d bytes=%lu expected=%lu total_errors=%lu\n",
        static_cast<int>(writeErr),
        static_cast<unsigned long>(bytes_written),
        static_cast<unsigned long>(bufferBytes),
        static_cast<unsigned long>(state.writeErrorCount));
  } else if (bytes_written != bufferBytes) {
    state.shortWriteCount += 1;
    SW_VERBOSE_SERIAL_PRINTF(
        "[WAVE_OUTPUT_WRITE] event=short phase=zero bytes=%lu expected=%lu total_short=%lu\n",
        static_cast<unsigned long>(bytes_written),
        static_cast<unsigned long>(bufferBytes),
        static_cast<unsigned long>(state.shortWriteCount));
  }

  if (!runRequested && state.currentAmplitude <= kAmplitudeEpsilon) {
    const esp_err_t zeroErr = i2s_zero_dma_buffer(I2S_PORT);
    const esp_err_t stopErr = i2s_stop(I2S_PORT);
    SW_VERBOSE_SERIAL_PRINTF(
        "[LAYER:OUTPUT_DRIVER] action=i2s_stop zero_dma=%d stop=%d reason=req_run_cleared\n",
        static_cast<int>(zeroErr),
        static_cast<int>(stopErr));
    state.i2sActive = false;
    state.currentAmplitude = 0.0f;
    setAudioRunState(state, false);
    uint32_t stopSequence = 0;
    portENTER_CRITICAL(&mux);
    wave_stop_sequence += 1;
    stopSequence = wave_stop_sequence;
    portEXIT_CRITICAL(&mux);
    SW_VERBOSE_SERIAL_PRINTF(
        "[WAVE_OUTPUT_STOP_COMPLETE] sequence=%lu reason=run_request_cleared\n",
        static_cast<unsigned long>(stopSequence));
    vTaskDelay(pdMS_TO_TICKS(RAMP_UPDATE_INTERVAL_MS == 0 ? 1 : RAMP_UPDATE_INTERVAL_MS));
    return;
  }

  setAudioRunState(state, false);
}

void WaveModule::emitWaveBlock(AudioTaskState& state,
                               const AudioTargets& targets,
                               float target_amplitude,
                               int16_t* buffer,
                               size_t bufferBytes) {
  const int32_t envelope_q15 =
      static_cast<int32_t>(lroundf(clampUnit(state.currentAmplitude) * 32767.0f));
  for (int i = 0; i < BUFFER_LEN; i++) {
    state.phaseAcc += state.currentPhaseInc;
    uint8_t idx = static_cast<uint8_t>(state.phaseAcc >> 24);

    const int16_t base_val = sine_lut[idx];
    int32_t scaled = static_cast<int32_t>(base_val) * envelope_q15;
    scaled /= 32767;
    if (scaled > 32767) scaled = 32767;
    if (scaled < -32768) scaled = -32768;

    const int16_t sample = static_cast<int16_t>(scaled);
    buffer[i * 2]     = sample;
    buffer[i * 2 + 1] = sample;
  }

  size_t bytes_written = 0;
  const uint32_t write_started_at_ms = millis();
  const esp_err_t writeErr =
      i2s_write(I2S_PORT, buffer, bufferBytes, &bytes_written, portMAX_DELAY);
  const uint32_t write_elapsed_ms = millis() - write_started_at_ms;
  if (writeErr != ESP_OK) {
    state.writeErrorCount += 1;
    SW_VERBOSE_SERIAL_PRINTF(
        "[WAVE_OUTPUT_WRITE] event=error phase=emit err=%d bytes=%lu expected=%lu total_errors=%lu\n",
        static_cast<int>(writeErr),
        static_cast<unsigned long>(bytes_written),
        static_cast<unsigned long>(bufferBytes),
        static_cast<unsigned long>(state.writeErrorCount));
  } else if (bytes_written != bufferBytes) {
    state.shortWriteCount += 1;
    SW_VERBOSE_SERIAL_PRINTF(
        "[WAVE_OUTPUT_WRITE] event=short phase=emit bytes=%lu expected=%lu total_short=%lu\n",
        static_cast<unsigned long>(bytes_written),
        static_cast<unsigned long>(bufferBytes),
        static_cast<unsigned long>(state.shortWriteCount));
  } else if (write_elapsed_ms >= kWaveWriteSlowWarnMs) {
    state.slowWriteCount += 1;
    SW_VERBOSE_SERIAL_PRINTF(
        "[WAVE_OUTPUT_WRITE] event=slow phase=emit write_ms=%lu bytes=%lu total_slow=%lu req_run=%d amplitude=%.3f\n",
        static_cast<unsigned long>(write_elapsed_ms),
        static_cast<unsigned long>(bytes_written),
        static_cast<unsigned long>(state.slowWriteCount),
        targets.runRequested ? 1 : 0,
        clampUnit(state.currentAmplitude));
  }
  if (state.startupPending && !state.startupFirstEmitLogged) {
    state.activeFirstEmitAtMs = millis();
    state.startupFirstEmitLogged = true;
    SW_VERBOSE_SERIAL_PRINTF(
        "[WAVE_OUTPUT_STARTUP] event=first_emit seq=%lu req_to_emit_ms=%lu i2s_to_emit_ms=%lu amplitude=%.3f phase_hz=%.2f write_ms=%lu\n",
        static_cast<unsigned long>(state.activeStartSequence),
        static_cast<unsigned long>(state.activeFirstEmitAtMs - state.activeStartRequestedAtMs),
        static_cast<unsigned long>(
            state.activeI2sStartedAtMs != 0
                ? (state.activeFirstEmitAtMs - state.activeI2sStartedAtMs) : 0),
        clampUnit(state.currentAmplitude),
        phaseIncrementToHz(state.currentPhaseInc),
        static_cast<unsigned long>(write_elapsed_ms));
  }
  setAudioRunState(state, true);

  if (state.startupPending &&
      state.startupFirstEmitLogged &&
      !state.startupRampCompleteLogged &&
      fabsf(state.currentAmplitude - target_amplitude) <= kAmplitudeEpsilon &&
      state.currentPhaseInc == targets.phaseInc) {
    state.startupRampCompleteLogged = true;
    SW_VERBOSE_SERIAL_PRINTF(
        "[WAVE_OUTPUT_STARTUP] event=ramp_complete seq=%lu req_to_complete_ms=%lu emit_to_complete_ms=%lu target_amp=%.3f phase_hz=%.2f\n",
        static_cast<unsigned long>(state.activeStartSequence),
        static_cast<unsigned long>(millis() - state.activeStartRequestedAtMs),
        static_cast<unsigned long>(
            state.activeFirstEmitAtMs != 0 ? (millis() - state.activeFirstEmitAtMs) : 0),
        clampUnit(target_amplitude),
        phaseIncrementToHz(state.currentPhaseInc));
    state.startupPending = false;
  }
}
