#!/usr/bin/env bash
set -euo pipefail

ROOT="$(git rev-parse --show-toplevel 2>/dev/null || pwd)"
cd "$ROOT"

git config core.hooksPath .githooks
chmod +x .githooks/pre-commit .githooks/pre-push scripts/check_ai_certificate.sh 2>/dev/null || true
echo "[ai-cert] Installed git hooks path: $(git config --get core.hooksPath)"
echo "[ai-cert] Pre-commit and pre-push block unless AI_CHANGE_CERTIFICATE.txt exists and has Status: ACTIVE."
