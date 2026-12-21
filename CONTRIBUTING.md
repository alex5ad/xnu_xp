# Contributing / Local Setup

## AI change certificate (required)

This repository uses a local AI-change certificate gate.

- `AI_CHANGE_CERTIFICATE.txt` must exist in the repo root.
- It must contain `Status: ACTIVE`.
- The file is intentionally gitignored (local-only). Do **not** commit it.

Builds and commits are blocked when the certificate is missing/inactive.

## One-time setup after clone

Enable the versioned Git hooks (local git config is not cloned):

```sh
./scripts/setup-git-hooks.sh
```

This sets `core.hooksPath=.githooks` for this repository so pre-commit and pre-push run `scripts/check_ai_certificate.sh`.

## Manual check

```sh
./scripts/check_ai_certificate.sh
```

## Notes

- `make` / `make image` also run the certificate check.
- The git hook blocks commits locally; use protected branches/CI/server-side policy for enforcement on remotes.
- Keep `xnu/` as a local reference checkout only (ignored; do not commit it as a gitlink).
