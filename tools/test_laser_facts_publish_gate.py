#!/usr/bin/env python3
"""Source gate: LaserModule must publish its measurement facts before it
changes the state machine, and whenever it releases the configuration lock.

SystemStateMachine reads LaserModule's facts only from
MeasurementFactsMailbox (docs/firmware_architecture.md section 6.6). The
mailbox is fresh only if:

1. every LaserStatePort method that changes state is called through
   syncedStatePort(), which publishes first. A plain
   `statePort->setRuntimeReady(...)` would make the state machine decide on
   stale facts, and no behavioural host test would notice, because
   LaserModule is not compiled on the host;
2. syncedStatePort() itself publishes before returning;
3. every `ScopedSemaphore lock(configurationRuntime.profileTransitionMutex)`
   is immediately followed by a `FactsPublishOnExit`.

The set of state-changing methods is read from LaserStatePort.h (non-const
pure virtuals), so a new port method is covered automatically. The script
also checks itself against planted violations, so a broken regex cannot pass
silently.
"""

from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
PORT_HEADER = ROOT / "src/core/LaserStatePort.h"
LASER_DIR = ROOT / "src/modules/laser"


def mutating_port_methods(header_text):
    methods = set()
    for match in re.finditer(r"virtual\s+[^;(]*?\b(\w+)\s*\(([^)]*)\)\s*(const)?\s*=\s*0\s*;",
                             header_text, re.S):
        name, _, is_const = match.groups()
        if not is_const:
            methods.add(name)
    return methods


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def direct_mutating_calls(source, methods):
    source = strip_comments(source)
    hits = []
    for match in re.finditer(r"\bstatePort\s*->\s*(\w+)\s*\(", source):
        if match.group(1) in methods:
            line = source.count("\n", 0, match.start()) + 1
            hits.append((line, match.group(1)))
    return hits


def unguarded_config_locks(source):
    source = strip_comments(source)
    hits = []
    for match in re.finditer(
            r"ScopedSemaphore\s+\w+\s*\(\s*configurationRuntime\.profileTransitionMutex\s*\)\s*;", source):
        following = source[match.end():match.end() + 300].strip()
        # Allowed between the lock and the guard: one "if (!lock.held()) continue|return ...;".
        held_check = re.match(r"if\s*\(\s*!\s*\w+\.held\(\)\s*\)\s*(continue|return)[^;]*;", following)
        if held_check:
            following = following[held_check.end():].strip()
        next_statement = following.split(";", 1)[0]
        if "FactsPublishOnExit" not in next_statement:
            hits.append(source.count("\n", 0, match.start()) + 1)
    return hits


def synced_port_publishes(source):
    match = re.search(r"LaserStatePort\*\s+LaserModule::syncedStatePort\(\)\s*\{(.*?)\n\}", source, re.S)
    if not match:
        return False
    body = strip_comments(match.group(1))
    publish = body.find("publishMeasurementFacts()")
    ret = body.find("return")
    return publish != -1 and ret != -1 and publish < ret


def self_check(methods):
    planted_call = "void f() {\n  statePort->setRuntimeReady(true);\n}\n"
    allowed_call = "void f() {\n  statePort->state();\n  // statePort->onUserOff();\n}\n"
    planted_lock = "ScopedSemaphore lock(configurationRuntime.profileTransitionMutex);\n  doWork();\n"
    guarded_lock = ("ScopedSemaphore lock(configurationRuntime.profileTransitionMutex);\n"
                    "  const FactsPublishOnExit publishFactsOnExit(*this);\n"
                    "ScopedSemaphore it(configurationRuntime.profileTransitionMutex);\n"
                    "  if (!it.held()) continue;\n  const FactsPublishOnExit p(*this);\n")
    late_guard = ("ScopedSemaphore it(configurationRuntime.profileTransitionMutex);\n"
                  "  if (!it.held()) continue;\n  doWork();\n  const FactsPublishOnExit p(*this);\n")
    bad_port = ("LaserStatePort* LaserModule::syncedStatePort() {\n  return statePort;\n"
                "  publishMeasurementFacts();\n}\n")
    problems = []
    if not {"setRuntimeReady", "onUserOff", "setStartReadiness", "handleFallSuspected"} <= methods:
        problems.append(f"port method parse looks wrong: {sorted(methods)}")
    if {"state", "fallStopEnabled", "activeFault"} & methods:
        problems.append("const getters were classified as state-changing")
    if not direct_mutating_calls(planted_call, methods):
        problems.append("planted direct call was not detected")
    if direct_mutating_calls(allowed_call, methods):
        problems.append("read-only call or comment was flagged")
    if not unguarded_config_locks(planted_lock):
        problems.append("planted unguarded lock was not detected")
    if unguarded_config_locks(guarded_lock):
        problems.append("guarded lock was flagged")
    if not unguarded_config_locks(late_guard):
        problems.append("guard placed after other work was accepted")
    if synced_port_publishes(bad_port):
        problems.append("publish after return was accepted")
    return problems


def main():
    methods = mutating_port_methods(PORT_HEADER.read_text())
    failures = [f"self-check: {p}" for p in self_check(methods)]

    files = sorted(LASER_DIR.glob("LaserModule*.cpp"))
    if len(files) < 5:
        failures.append(f"expected the five LaserModule*.cpp files, found {len(files)}")
    lock_count = 0
    for path in files:
        source = path.read_text()
        rel = path.relative_to(ROOT)
        for line, name in direct_mutating_calls(source, methods):
            failures.append(f"{rel}:{line}: statePort->{name}() bypasses syncedStatePort()")
        for line in unguarded_config_locks(source):
            failures.append(f"{rel}:{line}: config lock without FactsPublishOnExit right after it")
        lock_count += len(re.findall(r"ScopedSemaphore\s+\w+\s*\(\s*configurationRuntime\.profileTransitionMutex",
                                     strip_comments(source)))

    main_source = (LASER_DIR / "LaserModule.cpp").read_text()
    if not synced_port_publishes(main_source):
        failures.append("LaserModule::syncedStatePort() does not publish before returning")
    if lock_count == 0:
        failures.append("found no configuration lock sites; the pattern no longer matches the code")

    print(f"state-changing port methods: {', '.join(sorted(methods))}")
    print(f"files checked: {len(files)}; configuration lock sites: {lock_count}")
    if failures:
        for failure in failures:
            print(f"FAIL {failure}")
        return 1
    print("laser facts publish gate passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
