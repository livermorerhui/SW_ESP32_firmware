#!/usr/bin/env python3
"""Compare BLE command/ACK/NACK/EVT/DEBUG literals in src/ against formal contract docs.

Docs-only audit helper: it reads source and docs, never modifies anything.
Usage: python3 tools/ble_contract_gap_audit.py [--strict]
  --strict  exit 1 when any token is missing from the formal contract docs.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
FORMAL_DOCS = [
    "docs/01_ble_protocol/esp32_app_communication_semantics.md",
    "docs/01_ble_protocol/esp32_ble_safe_refactor_freeze_checklist.md",
    "docs/06_demo_app/demo_app_protocol.md",
    "docs/protocol/golden_frames/sonicwave_ble_frames_v1.jsonl",
]
# "PREFIX:NAME" or "PREFIX:NAME?" string literals (prefix >= 2 chars to skip log tags like "E:")
TOKEN = re.compile(r'"([A-Z][A-Z0-9_]+:[A-Z][A-Z0-9_]*\??)')
QUERY = re.compile(r'"([A-Z][A-Z0-9_]+\?)')
# CommandAckBuilder::simpleNack("REASON") emits "NACK:REASON" on the wire.
SIMPLE_NACK = re.compile(r'simpleNack\("([A-Z][A-Z0-9_]*)"\)')
# CommandDecoder parse errors are sent by BleTransport as "NACK:" + err.
DECODER = "src/core/CommandDecoder.cpp"
DECODER_ERR = re.compile(r'\berr = "([A-Z][A-Z0-9_]*)')


def collect():
    tokens = {}
    for p in sorted((ROOT / "src").rglob("*")):
        if p.suffix not in (".cpp", ".h", ".hpp", ".c"):
            continue
        for i, line in enumerate(p.read_text(errors="ignore").splitlines(), 1):
            rel = str(p.relative_to(ROOT))
            for rx in (TOKEN, QUERY):
                for m in rx.finditer(line):
                    tokens.setdefault(m.group(1), []).append(f"{rel}:{i}")
            for m in SIMPLE_NACK.finditer(line):
                tokens.setdefault("NACK:" + m.group(1), []).append(f"{rel}:{i}")
            if rel == DECODER:
                for m in DECODER_ERR.finditer(line):
                    tokens.setdefault("NACK:" + m.group(1), []).append(f"{rel}:{i}")
    return tokens


def present(token, text):
    return re.search(re.escape(token) + r"(?![A-Z0-9_])", text) is not None


def main():
    tokens = collect()
    formal = "\n".join((ROOT / d).read_text() for d in FORMAL_DOCS)
    other = "\n".join(p.read_text(errors="ignore") for p in (ROOT / "docs").rglob("*.md"))
    missing = [t for t in sorted(tokens) if not present(t, formal)]
    print(f"source tokens: {len(tokens)}  missing from formal contract docs: {len(missing)}")
    for t in missing:
        where = "other-docs" if present(t, other) else "NO-DOC"
        print(f"  {t:40} {where:10} {tokens[t][0]} (+{len(tokens[t]) - 1})")
    if "--strict" in sys.argv and missing:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
