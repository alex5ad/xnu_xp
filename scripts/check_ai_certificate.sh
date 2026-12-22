#!/usr/bin/env bash
set -euo pipefail

ROOT="$(git rev-parse --show-toplevel 2>/dev/null || pwd)"
CERT="$ROOT/AI_CHANGE_CERTIFICATE.txt"

warn() {
  echo "[ai-cert] WARNING: $1" >&2
  echo "[ai-cert] AI-assisted changes require a valid AI_CHANGE_CERTIFICATE.txt (Status: ACTIVE) in the repo root." >&2
  echo "[ai-cert] This hook cannot verify whether a commit is AI-made, so it does not block handmade commits." >&2
  echo "[ai-cert] Set STRICT_AI_CERT=1 to enforce the certificate check as a blocking error." >&2
}

fail() {
  echo "[ai-cert] ERROR: $1" >&2
  echo "[ai-cert] AI-assisted changes are blocked until a valid AI_CHANGE_CERTIFICATE.txt is present in the repo root." >&2
  echo "[ai-cert] Required: file exists and contains 'Status: ACTIVE'." >&2
  exit 1
}

STRICT="${STRICT_AI_CERT:-0}"

if [ ! -f "$CERT" ]; then
  if [ "$STRICT" = "1" ]; then fail "Missing $CERT"; else warn "Missing $CERT"; exit 0; fi
fi

if ! grep -Eq '^[[:space:]]*Status:[[:space:]]*ACTIVE[[:space:]]*$' "$CERT"; then
  if [ "$STRICT" = "1" ]; then fail "Certificate is not ACTIVE"; else warn "Certificate is not ACTIVE"; exit 0; fi
fi

echo "[ai-cert] OK: active AI change certificate found."
