# 开始就绪历史审计记录（2026-04-27～28）

> 状态：记录｜开始就绪合同中拆出的四段历史重构审计，保留当时动作顺序与测试证据；现行规则见 02_safety_state/start-readiness-contract.md｜核对：原文搬移（2026-12-01，M9），未逐条对照源码

## StableContract / StartGate Owner Freeze

2026-04-27 audit result:

- `LaserModule` owns `StableContractState`.
- `SystemStateMachine` owns final `requestStart` allow/reject.
- APP / Demo APP consume firmware truth through `SNAPSHOT.start_ready`,
  `SNAPSHOT.baseline_ready`, and `EVT:BASELINE`; they must not re-derive
  ESP32 start readiness from local UI state.

Frozen internal meanings:

- `runtime_ready` means presence / user-present evidence.
- `start_ready` is the formal start gate for laser-equipped non-BASE profiles.
- `baseline_ready` is baseline evidence, not the only start/continue owner.
- `WAVE:START` must keep returning `NACK:NOT_ARMED` for unmet readiness and
  `NACK:FAULT_LOCKED` for blocking faults.

Safe next refactor cut:

- Extract only the pure start-gate decision from `syncStartReadyContract`.
- Keep `StableContractState`, baseline latch/clear, `setStartReadiness` timing,
  leave clear, rhythm reset, and effective-zero lock/unlock in `LaserModule`
  until a separate contract audit approves moving them.

Implementation note:

- `StartGateContractEvaluator` now owns only the pure decision and reason
  calculation.
- `LaserModule` still owns state write-back and when to call
  `SystemStateMachine::setStartReadiness`.
- This extraction does not change `SNAPSHOT`, `EVT:BASELINE`, or `WAVE:START`
  behavior.

Diagnostics note:

- `START_GATE_DIAG` is a serial-only observability line.
- It reports the current evaluator reason and a low-frequency reason-count
  window for `measurement_invalid`, `user_not_present`, `baseline_not_ready`,
  `live_stable_not_ready`, `running_contract_hold`, and `idle_contract_ready`.
- It must not become an APP / Demo APP protocol dependency.
- It does not change `start_ready`, `baseline_ready`, BLE wire format, or
  `WAVE:START` ACK/NACK behavior.

## Baseline / Presence Owner Freeze

2026-04-27 audit result:

- `LaserModule` still owns the timing relationship between presence, stable
  latch, baseline latch, occupied-cycle cleanup, and start-readiness write-back.
- `SystemStateMachine` still owns `runtime_ready`, `start_ready`, leave action,
  and final `WAVE:START` allow/reject.
- `RhythmStateJudge` mirrors accepted baseline evidence for motion safety
  evaluation only; it must not become a waveform stop/start action owner.

Frozen internal meanings:

- `userPresent` is occupied/user-on-platform evidence.
- `runtime_ready` mirrors presence only and must not be used as the formal
  laser-equipped start gate by APPs.
- `stableReadyLive` is live stable-window evidence.
- `baselineReadyLatched` is durable baseline truth for the current occupied
  cycle.
- `start_ready` is derived from measurement health, presence, and durable
  baseline truth.

Do not move these actions in the first baseline/presence extraction:

- `SystemStateMachine::onUserOff`
- `SystemStateMachine::setRuntimeReady`
- `SystemStateMachine::setStartReadiness`
- occupied-cycle `lock/release`
- effective-zero lock/unlock
- `RhythmStateJudge::refreshBaselineFromStable`
- `RhythmStateJudge::reset`
- baseline clear ordering after confirmed leave

Safe next refactor cut:

- Extract presence/baseline pure decision helpers only.
- Return next state, changed flag, and reason.
- Keep action timing and all BLE protocol output in the current owners until a
  separate action-owner audit approves moving them.

Implementation note:

- `PresenceContractEvaluator` owns only the pure presence decision:
  `nextUserPresent`, `changed`, and `reason`.
- `BaselineEvidenceEvaluator` owns only the pure stable-window and baseline
  eligibility decision: window readiness, threshold pass/fail, next confirm
  count, and baseline eligibility.
- `LaserModule` still owns enter/exit counters, `invalidPresenceSamples`,
  candidate entry/reset, stable latch execution, occupied-cycle lock/release,
  `SystemStateMachine::onUserOff`, `SystemStateMachine::setRuntimeReady`, and
  all downstream action timing.

Validation note:

- `python3 tools/run_evaluator_unit_tests.py` covers the host-side pure
  evaluator contract without hardware.
- `python3 -m platformio run -e esp32s3` must still pass after evaluator
  changes.

## BaselineContract Diagnostics Freeze

2026-04-27 diagnostic implementation:

- `BASELINE_CONTRACT_DIAG_ENABLED` gates serial-only baseline contract
  diagnostics.
- `[BASELINE_CONTRACT] event=latch` records where baseline truth was latched:
  `stable_primary` or `rhythm_bridge`.
- `[BASELINE_CONTRACT] event=clear` records why durable baseline/start-ready
  bridge state was cleared, including the previous bridge state and weights.
- `[BASELINE_CONTRACT] event=start_ready_writeback` records each meaningful
  `SystemStateMachine::setStartReadiness` write-back transition, including
  source, top state, final reason, and weight.

Frozen boundaries:

- These diagnostics are serial evidence only.
- They must not become APP / Demo APP / backend protocol dependencies.
- They do not change `SNAPSHOT.start_ready`, `SNAPSHOT.baseline_ready`,
  `EVT:BASELINE`, `EVT:STREAM`, or `WAVE:START` ACK/NACK behavior.
- `LaserModule` still owns baseline latch/clear timing, start-ready write-back
  timing, occupied-cycle cleanup, and rhythm reset timing.
- `SystemStateMachine` still owns final start allow/reject behavior.

## Baseline Action Timing Freeze

2026-04-28 audit result:

- Baseline action timing is not a pure decision boundary. It currently spans
  `LaserModule`, `SystemStateMachine`, `RhythmStateJudge`, and `DualZeroState`.
- `LaserModule` remains the owner of action ordering for presence enter, stable
  latch, baseline latch, start-ready write-back, confirmed-leave clear,
  calibration/config/zero clear, and invalid-measurement recovery.
- `SystemStateMachine` remains the final owner of `runtime_ready`,
  `start_ready`, state transition, leave action, fault/pause handling, and
  `WAVE:START` allow/reject.
- `RhythmStateJudge` remains an evidence mirror for accepted baseline and
  motion-safety evaluation only.

Frozen action order:

- Presence enter locks effective-zero before stable/baseline latch.
- Stable latch updates `StableContractState` before
  `RhythmStateJudge::refreshBaselineFromStable`.
- `SystemStateMachine::setStartReadiness` is written back from
  `LaserModule::taskLoop` after `syncStableContractBridge`.
- Manual stop must not clear durable baseline while the user is still present.
- Confirmed leave clears occupied-cycle state, resets `RhythmStateJudge`, clears
  stable contract bridge, then writes `start_ready=false`.
- Calibration, device config, and zero changes remain strong clear paths and
  must not wait for the next normal measurement lifecycle.
- Invalid measurement is not the same as confirmed leave and must not directly
  own baseline clear.

Do not move in the next refactor cut:

- `SystemStateMachine::setStartReadiness`
- `SystemStateMachine::setRuntimeReady`
- `SystemStateMachine::onUserOff`
- `lockEffectiveZeroForOccupiedCycle`
- `releaseOccupiedCycle`
- `clearStableContractBridge`
- `RhythmStateJudge::reset`
- `RhythmStateJudge::refreshBaselineFromStable`

Safe next cut:

- Add read-only action evidence/snapshot helpers if needed.
- Centralize reason construction and before/after evidence logging.
- Keep all action execution timing in `LaserModule` until a later audit proves
  it can be moved without changing start/stop/leave behavior.

Implementation note:

- `BaselineActionStateSnapshot` and `BaselineActionWritebackEvidence` centralize
  the serial diagnostic evidence used by `[BASELINE_CONTRACT]`.
- They are read-only evidence structs. They do not execute actions, own state,
  or change call timing.
- `LaserModule` still invokes `SystemStateMachine::setStartReadiness`,
  `clearStableContractBridge`, `releaseOccupiedCycle`, and `RhythmStateJudge`
  methods at the same call sites.
- 2026-04-28 minimum device smoke confirmed the evidence path still emits
  `latch`, `start_ready_writeback`, and `clear` events, while normal
  connect/start/stop/leave behavior remains intact.
