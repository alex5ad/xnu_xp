#!/usr/bin/env bash
set -euo pipefail

ROOT="$(git rev-parse --show-toplevel 2>/dev/null || pwd)"
CERT="$ROOT/AI_CHANGE_CERTIFICATE.txt"

fail() {
  echo "[ai-cert] ERROR: $1" >&2
  echo "[ai-cert] AI-assisted changes are blocked until a valid AI_CHANGE_CERTIFICATE.txt is present in the repo root." >&2
  echo "[ai-cert] Required: file exists and contains 'Status: ACTIVE'." >&2
  exit 1
}

if [ ! -f "$CERT" ]; then
  fail "Missing $CERT"
fi

if ! grep -Eq '^[[:space:]]*Status:[[:space:]]*ACTIVE[[:space:]]*$' "$CERT"; then
  fail "Certificate is not ACTIVE"
fi

echo "[ai-cert] OK: active AI change certificate found."
