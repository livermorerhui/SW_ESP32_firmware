#include "modules/laser/ProductConfigStore.h"
#include <cassert>
#include <cstdio>

namespace {
using namespace FakeNvs;
constexpr auto Base = PlatformModel::BASE;
constexpr auto Plus = PlatformModel::PLUS;
constexpr auto None = SensorProfileId::NONE;
constexpr auto J100 = SensorProfileId::J100_485;
constexpr auto Cyd = SensorProfileId::CYD3S1612_IIC;

bool factoryLayout() { return true; }

void reset() {
  disk.clear();
  handles.clear();
  failAt = failCommitAt = -1;
  writes = commits = 0;
  failedRead.clear();
  failedOpen.clear();
  failCount = false;
}
bool save(ProductConfigStore& store, PlatformModel target,
          SensorProfileId profile = None, bool chooseLaser = false) {
  String reason;
  return store.saveIdentity(target, profile, chooseLaser, reason);
}
void checkSync(ProductConfigStore& store, PlatformModel expected) {
  ModelRecordsSnapshot records{};
  assert(store.records(records) && records.synchronized);
  for (const auto& r : {records.active, records.legacy, records.slot0, records.slot1})
    assert(r.state == ModelRecordState::VALID && r.model == expected);
  assert(store.load().config.platformModel == expected);
}
void migrate() {
  for (int withSlots = 0; withSlots < 3; ++withSlots) {
    reset();
    auto& old = disk["scale_cal"];
    old["cfg_model"] = {Type::U8, {0}};
    if (withSlots) {
      DeviceConfigSnapshot record{};
      record.generation = 26;
      record.platformModel = withSlots == 1 ? Base : Plus;
      uint8_t slot[DeviceConfigStore::kCommittedSize];
      DeviceConfigStore::encodeCommitted(record, slot);
      old["cfg_slot0"] = {Type::BLOB, {slot, slot + sizeof(slot)}};
    }
    const auto original = old;
    ProductConfigStore store;
    assert(store.begin() && store.initialize(factoryLayout).status == DeviceConfigStoreStatus::READY);
    assert(store.load().config.platformModel == Base && original == old);
    assert(disk.at("device_cfg").size() == 1 && !disk.at("device_cfg").count("laser_model"));
    // A later old image can change its own key, never the new runtime source.
    old["cfg_model"] = {Type::U8, {1}};
    assert(store.initialize(factoryLayout).config.platformModel == Base);
    ModelRecordsSnapshot records{};
    assert(store.records(records) && !records.synchronized);
    assert(save(store, Base));
    checkSync(store, Base);
    if (withSlots) assert(store.load().config.generation == 27);
  }
}
void malformedAndReadFailures() {
  reset();
  ProductConfigStore store;
  assert(store.begin());
  // No current/old config and an unproven factory layout is not a blank board.
  assert(store.initialize().status == DeviceConfigStoreStatus::CONFIG_ERROR);
  auto& old = disk["scale_cal"];
  assert(store.initialize(factoryLayout).status == DeviceConfigStoreStatus::CONFIG_ERROR);
  for (auto legacy : {Value{Type::U8,{1}}, Value{Type::BLOB,{0}}, Value{Type::U8,{99}}}) {
    old["cfg_model"] = legacy;
    assert(store.initialize(factoryLayout).status == DeviceConfigStoreStatus::CONFIG_ERROR);
  }
  old["cfg_model"] = {Type::U8,{0}};
  failedRead = "scale_cal/cfg_model";
  assert(store.initialize(factoryLayout).status == DeviceConfigStoreStatus::CONFIG_ERROR);
  failedRead.clear();
  auto& active = disk["device_cfg"];
  active["laser_model"] = {Type::U8,{1}};
  assert(store.initialize(factoryLayout).status == DeviceConfigStoreStatus::CONFIG_ERROR);
  active["cfg_model"] = {Type::BLOB,{0}};
  assert(store.initialize(factoryLayout).status == DeviceConfigStoreStatus::CONFIG_ERROR);
  const auto laser = active.at("laser_model");
  old["cfg_slot1"] = {Type::U8,{9}};
  old["cfg_slot0"] = {Type::BLOB,{0}};
  old["cfg_model"] = {Type::BLOB,{0}};
  assert(save(store, Plus));
  checkSync(store, Plus);
  assert(active.at("laser_model") == laser);
  failedRead = "device_cfg/laser_model";
  const auto beforeIo = disk;
  assert(!save(store, Plus) && beforeIo == disk);
  assert(save(store, Base));  // Base does not depend on the unreadable laser.
  assert(active.at("laser_model") == laser);
  failedRead.clear();
  assert(save(store, Plus));
  active["laser_model"] = {Type::BLOB,{99}};
  assert(save(store, Base));
  checkSync(store, Base);
  assert(save(store, Plus));
  checkSync(store, Plus);
  assert(store.load().config.laserState == ModelRecordState::INVALID);
  assert(save(store, Plus, None, true));
  assert(store.load().config.laserState == ModelRecordState::VALID);
  // A malformed but type-correct transaction must not make explicit RESET loop forever.
  active["model_target"] = {Type::U64,{0,255,0,0,0,0,0,0}};
  assert(save(store, Base));
  checkSync(store, Base);
  active["cfg_gen"] = {Type::U32,{255,255,255,255}};
  assert(save(store, Plus));
  checkSync(store, Plus);
  failedRead = "scale_cal/cfg_slot0";
  ModelRecordsSnapshot records{};
  assert(store.records(records) && !records.synchronized &&
         records.slot0.state == ModelRecordState::READ_FAILED);
  failedRead.clear();
}
void oldAnchorCannotReactivate() {
  reset();
  ProductConfigStore store;
  assert(store.begin() && store.initialize(factoryLayout).status == DeviceConfigStoreStatus::READY);
  assert(save(store, Plus));
  const auto collision = store.load().config.generation + 1;
  Preferences original;
  ProfileEmptyDistanceStore oldReader;
  for (uint32_t gen : {collision, collision + 1}) {
    assert(oldReader.set(original, true, J100, gen, 115.f, .10f,
                         ProfileEmptyBackendId::UART485).ok());
  }
  for (const auto& entry : original.values)
    disk["scale_cal"][entry.first] = {Type::BLOB, entry.second.bytes};
  assert(save(store, Plus, J100, true));
  const auto& slot = disk["scale_cal"]["cfg_slot1"].bytes;
  uint8_t buffer[DeviceConfigStore::kCommittedSize]{};
  memcpy(buffer, slot.data(), sizeof(buffer));
  DeviceConfigSnapshot legacy{};
  assert(DeviceConfigStore::decodeCommitted(buffer, legacy));
  assert(legacy.generation == collision + 2 && legacy.sensorProfile == J100);
  assert(oldReader.load(original, true, J100, legacy.generation).status == ProfileEmptyStoreStatus::STALE);
  assert(store.load().config.generation == collision);
  checkSync(store, Plus);
  failedRead = "scale_cal/pe_slot0";
  assert(save(store, Base));
  assert(save(store, Plus));
  memcpy(buffer, disk["scale_cal"]["cfg_slot1"].bytes.data(), sizeof(buffer));
  assert(DeviceConfigStore::decodeCommitted(buffer, legacy));
  assert(legacy.platformModel == Plus && legacy.sensorProfile == None);
  assert(store.load().config.sensorProfile == J100);
}

void retentionAndCutPoints() {
  reset();
  ProductConfigStore store;
  assert(store.begin() && store.initialize(factoryLayout).status == DeviceConfigStoreStatus::READY);
  checkSync(store, Base);
  assert(save(store, Plus));
  assert(save(store, Plus, J100, true));
  ProfileEmptyDistanceRecord empty{};
  assert(store.saveEmpty(store.load().config, 115.0f, empty));
  const auto initialRevision = empty.emptyRevision;
  CalibrationModel model{};
  model.coefficients[1] = 23.0f;
  assert(store.saveWeightModel(model));
  assert(store.saveEmpty(store.load().config, 115.0f, empty));
  assert(empty.emptyRevision == initialRevision + 1 && !disk["device_cfg"].count("weight_model"));
  assert(store.saveWeightModel(model));
  // A damaged revision must not let any phone reuse a previous fit after repair.
  auto config = store.load().config;
  disk["device_cfg"]["empty_dist_mm"] = {Type::U8,{42}};
  assert(store.empty(config).status == ProfileEmptyStoreStatus::CONFIG_ERROR);
  assert(store.saveEmpty(config, 115, empty));
  assert(empty.emptyRevision == 1 && empty.configGeneration > config.generation);
  assert(!disk["device_cfg"].count("weight_model"));
  assert(store.saveWeightModel(model));
  const auto previous = disk;
  const auto emptyBytes = previous.at("device_cfg").at("empty_dist_mm");
  const auto modelBytes = previous.at("device_cfg").at("weight_model");
  failedRead = "device_cfg/empty_dist_mm";
  assert(!store.saveEmpty(store.load().config, 130, empty));
  assert(previous == disk);
  failedRead.clear();
  int before = writes;
  assert(save(store, Base));
  const int operations = writes - before;
  assert(operations >= 6);
  before = writes;
  assert(save(store, Base) && writes == before);
  for (int cut = 1; cut <= operations; ++cut) {
    disk = previous;
    writes = 0;
    failAt = cut;
    assert(!save(store, Base));
    failAt = -1;
    ProductConfigStore reboot;
    assert(reboot.begin());
    const auto startup = reboot.initialize(factoryLayout);
    assert(startup.status == DeviceConfigStoreStatus::READY);
    if (cut == 1) assert(startup.config.platformModel == Plus); // No durable intent yet.
    else checkSync(reboot, Base);
    assert(save(reboot, Base));
    checkSync(reboot, Base);
    assert(save(reboot, Plus));
    checkSync(reboot, Plus);
    assert(reboot.load().config.sensorProfile == J100);
    assert(reboot.empty(reboot.load().config).record.distanceMm == 115);
    CalibrationModel after{};
    assert(reboot.weightModel(1.15f, after) == ModelRecordState::VALID &&
           after.coefficients[1] == 23.0f);
    assert(disk.at("device_cfg").at("empty_dist_mm") == emptyBytes);
    assert(disk.at("device_cfg").at("weight_model") == modelBytes);
  }
  // Cut after a physical write but before its commit acknowledgement. This
  // includes the final journal erase, when the target is already durable.
  for (int cut = 1; cut <= operations; ++cut) {
    disk = previous;
    commits = 0;
    failCommitAt = cut;
    assert(!save(store, Base));
    failCommitAt = -1;
    ProductConfigStore reboot;
    assert(reboot.begin() && reboot.initialize(factoryLayout).status == DeviceConfigStoreStatus::READY);
    checkSync(reboot, Base);
    assert(save(reboot, Plus));
  }
  assert(save(store, Plus, Cyd, true));
  assert(!disk.at("device_cfg").count("weight_model") && !disk.at("device_cfg").count("empty_dist_mm"));
  assert(save(store, Plus, J100, true));
  assert(store.empty(store.load().config).status == ProfileEmptyStoreStatus::UNSET);
}
}

int main() {
  migrate();
  malformedAndReadFailures();
  oldAnchorCannotReactivate();
  retentionAndCutPoints();
  std::puts("PASS: product config migration, diagnostics, repeated writes, cut points and Plus retention");
}
