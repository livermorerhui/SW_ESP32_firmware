#include "ProductConfigStore.h"

#include <cmath>
#include <cstring>


namespace {
constexpr char kActive[] = "device_cfg";
constexpr char kOld[] = "scale_cal";
constexpr char kModel[] = "cfg_model";
constexpr char kLaser[] = "laser_model";
constexpr char kGeneration[] = "cfg_gen";  // Existing BLE config-generation contract.
constexpr char kIntent[] = "model_target"; // Present only during a repair transaction.
constexpr char kEmpty[] = "empty_dist_mm";
constexpr char kWeight[] = "weight_model";
constexpr uint8_t kPreserveLaser = 0xFF;
using State = ModelRecordState;

class LegacyNamespace {
public:
  explicit LegacyNamespace(nvs_open_mode_t mode) : result(nvs_open(kOld, mode, &handle)) {}
  ~LegacyNamespace() { if (result == ESP_OK) nvs_close(handle); }
  nvs_handle_t handle = 0;
  esp_err_t result;
};

State readState(esp_err_t result) {
  switch (result) {
    case ESP_OK: return State::VALID;
    case ESP_ERR_NVS_NOT_FOUND: return State::ABSENT;
    case ESP_ERR_NVS_TYPE_MISMATCH:
    case ESP_ERR_NVS_INVALID_LENGTH: return State::INVALID;
    default: return State::READ_FAILED;
  }
}

esp_err_t get(nvs_handle_t h, const char* key, uint8_t& v) { return nvs_get_u8(h, key, &v); }
esp_err_t get(nvs_handle_t h, const char* key, uint32_t& v) { return nvs_get_u32(h, key, &v); }
esp_err_t get(nvs_handle_t h, const char* key, uint64_t& v) { return nvs_get_u64(h, key, &v); }
esp_err_t put(nvs_handle_t h, const char* key, uint8_t v) { return nvs_set_u8(h, key, v); }
esp_err_t put(nvs_handle_t h, const char* key, uint32_t v) { return nvs_set_u32(h, key, v); }
esp_err_t put(nvs_handle_t h, const char* key, uint64_t v) { return nvs_set_u64(h, key, v); }

template<typename T>
esp_err_t get(nvs_handle_t h, const char* key, T& v) {
  size_t length = sizeof(v);
  esp_err_t err = nvs_get_blob(h, key, &v, &length);
  return err == ESP_OK && length != sizeof(v) ? ESP_ERR_NVS_INVALID_LENGTH : err;
}
template<typename T>
esp_err_t put(nvs_handle_t h, const char* key, const T& v) {
  return nvs_set_blob(h, key, &v, sizeof(v));
}

bool erase(nvs_handle_t h, const char* key) {
  const esp_err_t err = nvs_erase_key(h, key);
  return err == ESP_ERR_NVS_NOT_FOUND || (err == ESP_OK && nvs_commit(h) == ESP_OK);
}

// An explicit repair may replace a value with the wrong persisted type.
// A genuine I/O failure never constitutes permission to erase a record.
template<typename T>
bool writeVerified(nvs_handle_t h, const char* key, const T& value) {
  T actual{};
  State state = readState(get(h, key, actual));
  if (state == State::READ_FAILED) return false;
  if (state == State::VALID && memcmp(&value, &actual, sizeof(value)) == 0) return true;
  esp_err_t err = put(h, key, value);
  if (err == ESP_ERR_NVS_TYPE_MISMATCH && erase(h, key)) err = put(h, key, value);
  return err == ESP_OK && nvs_commit(h) == ESP_OK &&
      get(h, key, actual) == ESP_OK && memcmp(&value, &actual, sizeof(value)) == 0;
}

ModelRecord modelRecord(nvs_handle_t h) {
  ModelRecord record{};
  uint8_t raw = 0;
  record.state = readState(get(h, kModel, raw));
  if (record.state == State::VALID) {
    record.model = static_cast<PlatformModel>(raw);
    if (!isKnownPlatformModel(record.model)) record.state = State::INVALID;
  }
  return record;
}

State readLaser(nvs_handle_t h, SensorProfileId& profile) {
  uint8_t raw = 0;
  State state = readState(get(h, kLaser, raw));
  if (state == State::VALID) {
    auto candidate = static_cast<SensorProfileId>(raw);
    if (!isKnownSensorProfile(candidate)) return State::INVALID;
    profile = candidate;
  }
  return state;
}

ModelRecord slotRecord(nvs_handle_t h, const char* key, DeviceConfigSnapshot& config) {
  ModelRecord record{};
  uint8_t bytes[DeviceConfigStore::kCommittedSize]{};
  record.state = readState(get(h, key, bytes));
  if (record.state == State::VALID) {
    if (DeviceConfigStore::decodeCommitted(bytes, config)) record.model = config.platformModel;
    else record.state = State::INVALID;
  }
  return record;
}

void isolateOldCalibration(nvs_handle_t old, SensorProfileId& profile, uint32_t& generation) {
  if (profile == SensorProfileId::NONE) return;
  uint32_t excluded[2]{};
  size_t count = 0;
  for (const char* key : {"pe_slot0", "pe_slot1"}) {
    uint8_t bytes[ProfileEmptyDistanceStore::kSchema1Bytes]{};
    State state = readState(get(old, key, bytes));
    if (state == State::READ_FAILED) {
      // Original firmware supports Plus without a laser. An unreadable old
      // anchor cannot be safely rebound to the independently commissioned one.
      profile = SensorProfileId::NONE;
      return;
    }
    if (state == State::VALID &&
        ProfileEmptyDistanceStore::bindingGeneration(bytes, profile, excluded[count])) ++count;
  }
  while ((count > 0 && generation == excluded[0]) ||
         (count > 1 && generation == excluded[1])) {
    generation = generation == UINT32_MAX ? 1 : generation + 1;
  }
}

bool validIntent(uint64_t intent) {
  const auto model = static_cast<PlatformModel>(intent & 0xff);
  const auto laser = static_cast<uint8_t>(intent >> 8);
  return isKnownPlatformModel(model) && ((intent >> 16) & 0xffff) == 0 && (intent >> 32) != 0 &&
      (laser == kPreserveLaser ||
       (model == PlatformModel::PLUS && isKnownSensorProfile(static_cast<SensorProfileId>(laser))));
}

struct EmptyRecord {
  uint32_t revision;
  float distanceMm; // Zero is the committed UNSET tombstone.
};
struct ModelCoefficients {
  uint32_t type;
  float abc[3];
};
static_assert(sizeof(EmptyRecord) == 8 && sizeof(ModelCoefficients) == 16, "NVS layout");
} // namespace

ProductConfigStore::~ProductConfigStore() {
  if (active_) nvs_close(active_);
}

bool ProductConfigStore::begin() {
  if (active_) return true;
  return nvs_open(kActive, NVS_READWRITE, &active_) == ESP_OK;
}

const char* ProductConfigStore::activeNamespace() const { return active_ ? kActive : nullptr; }

DeviceConfigLoadResult ProductConfigStore::initialize(bool (*hasFactoryLayout)()) {
  if (!active_) return load();
  uint64_t intent = 0;
  State pending = readState(get(active_, kIntent, intent));
  if (pending == State::VALID) {
    if (!finishIdentity(intent)) return {};
  } else if (pending != State::ABSENT) return {};
  const ModelRecord current = modelRecord(active_);
  if (current.state != State::ABSENT) return load();

  size_t entries = 0;
  if (nvs_get_used_entry_count(active_, &entries) != ESP_OK || entries != 0) return {};
  LegacyNamespace old(NVS_READONLY);
  if (old.result == ESP_OK) {
    const ModelRecord legacy = modelRecord(old.handle);
    if (legacy.state != State::VALID || legacy.model != PlatformModel::BASE) return {};
    // Already-shipped Base. Historical slots and Plus data remain untouched.
    if (!writeVerified(active_, kModel, uint8_t{0})) return {};
  } else if (old.result == ESP_ERR_NVS_NOT_FOUND && hasFactoryLayout && hasFactoryLayout()) {
    // Factory app0, erased alternate image and no current/legacy configuration.
    String reason;
    if (!saveIdentity(PlatformModel::BASE, SensorProfileId::NONE, false, reason)) return {};
  } else return {};
  return load();
}

DeviceConfigLoadResult ProductConfigStore::load() const {
  DeviceConfigLoadResult result{};
  if (!active_) {
    result.status = DeviceConfigStoreStatus::STORAGE_UNAVAILABLE;
    return result;
  }
  uint64_t intent = 0;
  if (readState(get(active_, kIntent, intent)) != State::ABSENT) return result;
  ModelRecord record = modelRecord(active_);
  if (record.state != State::VALID) return result;
  auto& config = result.config;
  config.platformModel = record.model;
  config.laserInstalled = platformModelImpliesLaserInstalled(record.model);
  config.schema1Managed = true;
  State gen = readState(get(active_, kGeneration, config.generation));
  if (gen != State::VALID && gen != State::ABSENT) return result;
  if (record.model == PlatformModel::PLUS) {
    config.laserState = readLaser(active_, config.sensorProfile);
  }
  result.status = record.model == PlatformModel::BASE || record.model == PlatformModel::PLUS
      ? DeviceConfigStoreStatus::READY : DeviceConfigStoreStatus::LEGACY_RESERVED;
  return result;
}

bool ProductConfigStore::records(ModelRecordsSnapshot& out) const {
  uint32_t unused = 0;
  return readRecords(out, unused);
}

bool ProductConfigStore::readRecords(ModelRecordsSnapshot& out, uint32_t& highestLegacyGeneration) const {
  highestLegacyGeneration = 0;
  out = {};
  if (!active_) return false;
  out.active = modelRecord(active_);
  SensorProfileId profile = SensorProfileId::NONE;
  out.laserState = readLaser(active_, profile);
  if (out.active.model != PlatformModel::PLUS) profile = SensorProfileId::NONE;
  LegacyNamespace old(NVS_READONLY);
  if (old.result != ESP_OK) {
    out.legacy.state = out.slot0.state = out.slot1.state = readState(old.result);
    return true;
  }
  out.legacy = modelRecord(old.handle);
  DeviceConfigSnapshot s0{}, s1{};
  out.slot0 = slotRecord(old.handle, "cfg_slot0", s0);
  out.slot1 = slotRecord(old.handle, "cfg_slot1", s1);
  // Independently commissioned older images may already have advanced their
  // generation. Avoid reactivating an old anchor on downgrade by reusing it.
  if (out.slot0.state == State::VALID) highestLegacyGeneration = s0.generation;
  if (out.slot1.state == State::VALID && s1.generation > highestLegacyGeneration)
    highestLegacyGeneration = s1.generation;
  uint8_t legacyLaser = 0;
  uint32_t generation = 0;
  const State gen = readState(get(active_, kGeneration, generation));
  isolateOldCalibration(old.handle, profile, generation);

  uint64_t pending = 0;
  out.synchronized = out.active.state == State::VALID && out.legacy.state == State::VALID &&
      (out.active.model != PlatformModel::PLUS || out.laserState != State::READ_FAILED) &&
      out.slot0.state == State::VALID && out.slot1.state == State::VALID &&
      out.legacy.model == out.active.model && s0.platformModel == out.active.model &&
      s1.platformModel == out.active.model && s0.sensorProfile == profile &&
      s1.sensorProfile == profile && (gen == State::VALID || gen == State::ABSENT) &&
      s0.generation == generation && s1.generation == generation &&
      get(old.handle, "cfg_laser", legacyLaser) == ESP_OK &&
      legacyLaser == platformModelImpliesLaserInstalled(out.active.model) &&
      readState(get(active_, kIntent, pending)) == State::ABSENT;
  return true;
}

bool ProductConfigStore::saveIdentity(PlatformModel model, SensorProfileId profile,
                                     bool changeProfile, String& reason, bool advanceGeneration) {
  if (!active_) { reason = "STORAGE_FAILED"; return false; }
  if (!isKnownPlatformModel(model) || !isKnownSensorProfile(profile) ||
      (changeProfile && model != PlatformModel::PLUS)) {
    reason = "INVALID_COMBINATION";
    return false;
  }
  ModelRecordsSnapshot before{};
  uint32_t legacyGeneration = 0;
  readRecords(before, legacyGeneration);
  SensorProfileId storedProfile = SensorProfileId::NONE;
  const State laser = changeProfile ? readLaser(active_, storedProfile) : State::ABSENT;
  if (before.active.state == State::READ_FAILED || before.legacy.state == State::READ_FAILED ||
      before.slot0.state == State::READ_FAILED || before.slot1.state == State::READ_FAILED ||
      (model == PlatformModel::PLUS && before.laserState == State::READ_FAILED) ||
      laser == State::READ_FAILED) {
    reason = "READ_FAILED";
    return false;
  }
  const bool profileChanged = changeProfile &&
      (laser != State::VALID || storedProfile != profile);
  if (!advanceGeneration && before.synchronized && before.active.model == model && !profileChanged) return true;

  const uint8_t requested = changeProfile ? static_cast<uint8_t>(profile) : kPreserveLaser;
  uint64_t pending = 0;
  State state = readState(get(active_, kIntent, pending));
  if (state == State::READ_FAILED) { reason = "READ_FAILED"; return false; }
  if (state != State::VALID || !validIntent(pending) || static_cast<uint16_t>(pending) !=
      (static_cast<uint16_t>(requested) << 8 | static_cast<uint8_t>(model))) {
    uint32_t gen = 0;
    State generationState = readState(get(active_, kGeneration, gen));
    if (generationState == State::READ_FAILED) { reason = "READ_FAILED"; return false; }
    // UINT32_MAX is a reserved recovery boundary. Keep zero for pre-migration.
    // Epochs only fence commands within their BLE connection; the independent
    // empty anchor/model have their own explicit invalidation rules.
    if (legacyGeneration > gen) gen = legacyGeneration;
    const uint32_t nextGeneration = gen >= UINT32_MAX - 1 ? 1 : gen + 1;
    pending = (static_cast<uint64_t>(nextGeneration) << 32) |
        (static_cast<uint64_t>(requested) << 8) | static_cast<uint8_t>(model);
    if (!writeVerified(active_, kIntent, pending)) { reason = "STORAGE_FAILED"; return false; }
  }
  if (!finishIdentity(pending)) { reason = "STORAGE_FAILED"; return false; }
  ModelRecordsSnapshot after{};
  if (!records(after) || !after.synchronized || after.active.model != model) {
    reason = "VERIFY_FAILED";
    return false;
  }
  return true;
}

bool ProductConfigStore::finishIdentity(uint64_t intent) {
  const auto model = static_cast<PlatformModel>(intent & 0xff);
  const auto laser = static_cast<uint8_t>((intent >> 8) & 0xff);
  const uint32_t gen = static_cast<uint32_t>(intent >> 32);
  if (!validIntent(intent)) return false;

  if (!writeVerified(active_, kModel, static_cast<uint8_t>(model)) ||
      !writeVerified(active_, kGeneration, gen)) return false;
  if (laser != kPreserveLaser) {
    SensorProfileId previous = SensorProfileId::NONE;
    State state = readLaser(active_, previous);
    if (state == State::READ_FAILED) return false;
    if (state != State::VALID || static_cast<uint8_t>(previous) != laser) {
      if (!clearWeightModel() || !erase(active_, kEmpty) ||
          !writeVerified(active_, kLaser, laser)) return false;
    }
  }
  DeviceConfigSnapshot target{};
  target.platformModel = model;
  target.laserInstalled = platformModelImpliesLaserInstalled(model);
  target.generation = gen;
  if (model == PlatformModel::PLUS && readLaser(active_, target.sensorProfile) == State::READ_FAILED)
    return false;
  LegacyNamespace old(NVS_READWRITE);
  if (old.result != ESP_OK) return false;
  isolateOldCalibration(old.handle, target.sensorProfile, target.generation);
  uint8_t slot[DeviceConfigStore::kCommittedSize]{};
  DeviceConfigStore::encodeCommitted(target, slot);
  if (!writeVerified(old.handle, kModel, static_cast<uint8_t>(model)) ||
      !writeVerified(old.handle, "cfg_laser", static_cast<uint8_t>(target.laserInstalled)) ||
      !writeVerified(old.handle, "cfg_slot0", slot) ||
      !writeVerified(old.handle, "cfg_slot1", slot)) return false;
  return erase(active_, kIntent);
}

ProfileEmptyLoadResult ProductConfigStore::empty(const DeviceConfigSnapshot& config) const {
  ProfileEmptyLoadResult result{};
  auto& out = result.record;
  out.sensorProfile = config.sensorProfile;
  out.configGeneration = config.generation;
  if (config.laserState == State::INVALID) return result;
  if (config.laserState == State::READ_FAILED) {
    result.status = ProfileEmptyStoreStatus::STORAGE_UNAVAILABLE;
    return result;
  }
  if (config.platformModel != PlatformModel::PLUS || config.sensorProfile == SensorProfileId::NONE) {
    result.status = ProfileEmptyStoreStatus::UNSET;
    return result;
  }
  EmptyRecord data{};
  const State state = readState(get(active_, kEmpty, data));
  if (state == State::ABSENT) { result.status = ProfileEmptyStoreStatus::UNSET; return result; }
  if (state == State::READ_FAILED) { result.status = ProfileEmptyStoreStatus::STORAGE_UNAVAILABLE; return result; }
  if (state != State::VALID || !std::isfinite(data.distanceMm) || data.distanceMm < 0.0f ||
      !data.revision || data.revision == UINT32_MAX) return result;
  out.emptyRevision = data.revision;
  out.distanceMm = data.distanceMm;
  out.isSet = data.distanceMm > 0;
  result.status = out.isSet ? ProfileEmptyStoreStatus::SET : ProfileEmptyStoreStatus::UNSET;
  if (out.isSet) {
    const bool cyd = config.sensorProfile == SensorProfileId::CYD3S1612_IIC;
    out.toleranceMm = cyd ? 1.0f : 0.10f;
    out.backend = cyd ? ProfileEmptyBackendId::IIC : ProfileEmptyBackendId::UART485;
  }
  return result;
}

bool ProductConfigStore::saveEmpty(const DeviceConfigSnapshot& config, float distanceMm,
                                   ProfileEmptyDistanceRecord& out) {
  if (!active_ || config.platformModel != PlatformModel::PLUS ||
      config.sensorProfile == SensorProfileId::NONE || !std::isfinite(distanceMm) || distanceMm < 0)
    return false;
  const auto current = empty(config);
  if (current.status == ProfileEmptyStoreStatus::STORAGE_UNAVAILABLE) return false;
  DeviceConfigSnapshot context = config;
  uint32_t revision = current.record.emptyRevision + 1;
  if (current.status == ProfileEmptyStoreStatus::CONFIG_ERROR || revision == UINT32_MAX) {
    // With an unreadable revision history, a new anchor must not authorize
    // another phone's old calibration points for the same generation.
    String reason;
    if (!saveIdentity(config.platformModel, config.sensorProfile, false, reason, true))
      return false;
    const auto loaded = load();
    if (loaded.status != DeviceConfigStoreStatus::READY ||
        loaded.config.sensorProfile != config.sensorProfile ||
        loaded.config.generation == config.generation) return false;
    context = loaded.config;
    revision = 1;
  }
  const EmptyRecord data{revision, distanceMm};
  if (!clearWeightModel() || !writeVerified(active_, kEmpty, data)) return false;
  const auto saved = empty(context);
  out = saved.record;
  return (saved.status == ProfileEmptyStoreStatus::SET || saved.status == ProfileEmptyStoreStatus::UNSET)
      && out.emptyRevision == data.revision && out.distanceMm == distanceMm;
}

ModelRecordState ProductConfigStore::weightModel(float reference, CalibrationModel& out) const {
  ModelCoefficients data{};
  State state = readState(get(active_, kWeight, data));
  if (state != State::VALID) return state;
  if ((data.type != 1 && data.type != 2) || !std::isfinite(data.abc[0]) ||
      !std::isfinite(data.abc[1]) || !std::isfinite(data.abc[2]) ||
      (data.type == 1 && data.abc[0] != 0.0f)) return State::INVALID;
  out.type = static_cast<CalibrationModelType>(data.type);
  out.referenceDistance = reference;
  memcpy(out.coefficients, data.abc, sizeof(data.abc));
  return State::VALID;
}

bool ProductConfigStore::saveWeightModel(const CalibrationModel& model) {
  ModelCoefficients data{};
  data.type = static_cast<uint32_t>(model.type);
  memcpy(data.abc, model.coefficients, sizeof(data.abc));
  return writeVerified(active_, kWeight, data);
}

bool ProductConfigStore::clearWeightModel() {
  if (!erase(active_, kWeight)) return false;
  ModelCoefficients check{};
  return get(active_, kWeight, check) == ESP_ERR_NVS_NOT_FOUND;
}
