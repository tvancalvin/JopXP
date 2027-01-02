#!/usr/bin/env bash
# Build, check and publish a JopXP release.
# Default flow: clean check -> build -> NSIS setup + ZIP -> check_release ->
# annotated tag -> GitHub release assets -> push branch and tag.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

usage() {
    cat <<'EOF'
Usage: bash scripts/release.sh [options]

Reads the version from scripts/JopXP.nsi and builds/publishes that release.

Options:
  --prepare          Build, package and run check_release. No git or GitHub changes.
  --no-push          Build, package, check and create/verify the local tag only.
                     Do not push and do not create/update the GitHub release.
  --skip-release     Build, package, check, tag and push, but do not create or
                     update the GitHub release.
  --allow-dirty      Allow running with uncommitted changes (off by default).
  -h, --help         Show this help.

Environment:
  MAKENSIS           Path to makensis. Defaults to the cached NSIS Linux binary,
                     then to makensis on PATH.
  RELEASE_NOTES_FILE Optional Markdown notes passed to gh release create.

Default flow:
  1. Require a clean git tree.
  2. bash scripts/build.sh
  3. Build dist/JopXP-<version>-Setup.exe with NSIS.
  4. Build dist/JopXP-<version>-win32.zip.
  5. bash scripts/check_release.sh
  6. Create annotated tag v<version>, or verify it points at HEAD.
  7. Push the current branch and tag to origin.
  8. Create a prerelease with both assets, or replace assets on an existing release.

Examples:
  bash scripts/release.sh --prepare
  bash scripts/release.sh --no-push
  bash scripts/release.sh
EOF
}

PREPARE=0
NO_PUSH=0
SKIP_RELEASE=0
ALLOW_DIRTY=0

while [ $# -gt 0 ]; do
    case "$1" in
        --prepare) PREPARE=1 ;;
        --no-push) NO_PUSH=1 ;;
        --skip-release) SKIP_RELEASE=1 ;;
        --allow-dirty) ALLOW_DIRTY=1 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "ERROR: unknown option: $1" >&2; echo "Try: bash scripts/release.sh --help" >&2; exit 2 ;;
    esac
    shift
done

fail() {
    echo "ERROR: $*" >&2
    exit 1
}

VERSION="$(sed -n 's#^[[:space:]]*OutFile[[:space:]]*"../dist/JopXP-\(.*\)-Setup\.exe"[[:space:]]*$#\1#p' scripts/JopXP.nsi | head -1)"
[ -n "$VERSION" ] || fail "could not read version from scripts/JopXP.nsi"

TAG="v${VERSION}"
SETUP="dist/JopXP-${VERSION}-Setup.exe"
ZIP="dist/JopXP-${VERSION}-win32.zip"
EXE="dist/JopXP.exe"
CHM="dist/JopXP.chm"
if [ "${VERSION%-beta}" != "$VERSION" ]; then
    TITLE="JopXP ${VERSION%-beta} Beta"
else
    TITLE="JopXP ${VERSION}"
fi

if [ "$PREPARE" -eq 0 ]; then
    if [ "$ALLOW_DIRTY" -eq 0 ]; then
        if [ -n "$(git status --porcelain)" ]; then
            fail "working tree has uncommitted changes (use --allow-dirty to override)"
        fi
    fi
    if [ "$NO_PUSH" -eq 0 ] && [ "$SKIP_RELEASE" -eq 0 ]; then
        command -v gh >/dev/null 2>&1 || fail "gh is not installed"
    fi
fi

command -v zip >/dev/null 2>&1 || fail "zip is not installed"
command -v unzip >/dev/null 2>&1 || fail "unzip is not installed"

MAKENSIS_BIN="${MAKENSIS:-}"
if [ -z "$MAKENSIS_BIN" ]; then
    CACHED_NSIS="/home/tvan/.cache/electron-builder/nsis-3.0.4.1/nsis-3.0.4.1-1mx3n/linux/makensis"
    if [ -x "$CACHED_NSIS" ]; then
        MAKENSIS_BIN="$CACHED_NSIS"
    else
        MAKENSIS_BIN="$(command -v makensis || true)"
    fi
fi
[ -n "$MAKENSIS_BIN" ] && [ -x "$MAKENSIS_BIN" ] || fail "makensis not found (set MAKENSIS or install NSIS)"

echo "==> Version: $VERSION (tag $TAG)"
echo "==> Building JopXP"
bash scripts/build.sh
[ -f "$EXE" ] || fail "missing $EXE after build"
[ -f "$CHM" ] || fail "missing $CHM after build (build the help file first)"
for lang in en es fr; do
    [ -f "dist/lang/$lang.ini" ] || fail "missing dist/lang/$lang.ini after build"
done

echo "==> Building setup EXE"
"$MAKENSIS_BIN" scripts/JopXP.nsi
[ -f "$SETUP" ] || fail "missing $SETUP after NSIS build"

echo "==> Building ZIP"
rm -f "$ZIP"
( cd dist && zip -9 -r "$ROOT/$ZIP" JopXP.exe JopXP.chm lang )
zip -9 -j "$ZIP" README.md
[ -f "$ZIP" ] || fail "missing $ZIP after zip"
for zf in JopXP.exe JopXP.chm README.md lang/en.ini lang/es.ini lang/fr.ini; do
    unzip -Z1 "$ZIP" | grep -qx "$zf" || fail "$ZIP is missing $zf"
done
ls -l "$SETUP" "$ZIP"

echo "==> Running release setup/uninstaller check"
bash scripts/check_release.sh

if [ "$PREPARE" -eq 1 ]; then
    echo "PREPARED: $SETUP and $ZIP"
    exit 0
fi

echo "==> Checking tag $TAG"
if git rev-parse -q --verify "refs/tags/$TAG" >/dev/null 2>&1; then
    TAG_COMMIT="$(git rev-list -n1 "$TAG")"
    HEAD_COMMIT="$(git rev-parse HEAD)"
    if [ "$TAG_COMMIT" != "$HEAD_COMMIT" ]; then
        fail "tag $TAG already points to $TAG_COMMIT, not HEAD ($HEAD_COMMIT); bump the version or move the tag explicitly"
    fi
    echo "Tag $TAG already points at HEAD."
else
    git tag -a "$TAG" -m "$TITLE"
    echo "Created annotated tag $TAG."
fi

if [ "$NO_PUSH" -eq 1 ]; then
    echo "LOCAL READY: $TAG is tagged locally; push skipped (--no-push)"
    exit 0
fi

BRANCH="$(git rev-parse --abbrev-ref HEAD)"
[ "$BRANCH" != "HEAD" ] || fail "detached HEAD; check out a branch before releasing"

echo "==> Pushing $BRANCH and $TAG"
git push origin "$BRANCH"
git push origin "$TAG"

if [ "$SKIP_RELEASE" -eq 1 ]; then
    echo "PUSHED: branch and tag pushed; GitHub release skipped (--skip-release)"
    exit 0
fi

echo "==> Publishing GitHub release $TAG"
if gh release view "$TAG" >/dev/null 2>&1; then
    gh release upload "$TAG" "$SETUP" "$ZIP" --clobber
    echo "Updated assets on existing release $TAG."
else
    NOTES_ARGS=(--generate-notes)
    if [ -n "${RELEASE_NOTES_FILE:-}" ]; then
        [ -f "$RELEASE_NOTES_FILE" ] || fail "notes file not found: $RELEASE_NOTES_FILE"
        NOTES_ARGS=(--notes-file "$RELEASE_NOTES_FILE")
    fi
    gh release create "$TAG" "$SETUP" "$ZIP" --title "$TITLE" --prerelease "${NOTES_ARGS[@]}"
    echo "Created release $TAG."
fi

echo "DONE: https://github.com/tvancalvin/JopXP/releases/tag/$TAG"
