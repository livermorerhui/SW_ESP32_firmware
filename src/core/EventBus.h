#pragma once
#include "Types.h"

enum class EventType : uint8_t {
  STATE,
  WAVE_OUTPUT,
  FAULT,
  SAFETY,
  STABLE_WEIGHT,
  PARAMS,
  STREAM,
  BASELINE_MAIN,
  STOP,
  SNAPSHOT
};

struct Event {
  EventType type;
  TopState state = TopState::IDLE;
  FaultCode fault = FaultCode::NONE;
  SafetySignalKind safety = SafetySignalKind::NONE;
  bool waveStopped = false;
  bool waveOutputActive = false;
  float v1 = 0;     // weight/dist/zero
  float v2 = 0;     // weight/factor
  uint32_t ts_ms = 0;

  // baseline-main verification contract。
  // 只有 EventType::BASELINE_MAIN / STOP 会使用这些字段。
  bool startReady = false;
  bool baselineReady = false;
  float stableWeightKg = 0.0f;
  float mainMa12WeightKg = 0.0f;
  float deviationKg = 0.0f;
  float ratio = 0.0f;
  uint32_t abnormalDurationMs = 0;
  uint32_t dangerDurationMs = 0;
  char mainState[24] = {0};
  char stopReasonText[48] = {0};
  char stopSourceText[32] = {0};

  // Formal continuous measurement plane payload.
  uint32_t sampleSeq = 0;
  bool measurementValid = false;
  bool distanceValid = false;
  bool weightValid = false;
  bool ma12Ready = false;
  float distance = 0.0f;
  float weightKg = 0.0f;
  float ma12WeightKg = 0.0f;
  char measurementReason[32] = {0};
  char distanceReason[32] = {0};
  char weightReason[32] = {0};
  char sensorBackend[24] = {0};
};

class EventSink {
public:
  virtual void onEvent(const Event& e) = 0;
  virtual ~EventSink() = default;
};

class EventBus {
public:
  void setSink(EventSink* s) {
    sinkCount = 0;
    if (s) sinks[sinkCount++] = s;
  }
  void addSink(EventSink* s) {
    if (!s || sinkCount >= kMaxSinks) return;
    for (uint8_t i = 0; i < sinkCount; ++i) {
      if (sinks[i] == s) return;
    }
    sinks[sinkCount++] = s;
  }
  void publish(const Event& e) {
    for (uint8_t i = 0; i < sinkCount; ++i) {
      if (sinks[i]) sinks[i]->onEvent(e);
    }
  }
private:
  static constexpr uint8_t kMaxSinks = 4;
  EventSink* sinks[kMaxSinks]{};
  uint8_t sinkCount = 0;
};
