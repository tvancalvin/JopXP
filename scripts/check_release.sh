#!/usr/bin/env bash
# Smoke-test the current release setup EXE under Wine.
# Run after building the setup EXE:
#   makensis scripts/JopXP.nsi
#   bash scripts/check_release.sh
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1

SETUP="dist/JopXP-0.3.6-beta-Setup.exe"
RELEASE_EXE="dist/JopXP.exe"
RELEASE_CHM="dist/JopXP.chm"
RELEASE_README="README.md"

fail() {
    echo "FAIL: $*"
    exit 1
}

pass() {
    echo "PASS: $*"
}

winpath() {
    local p="$1"
    printf 'Z:%s' "${p//\//\\}"
}

command -v wine >/dev/null 2>&1 || fail "wine is not installed"
command -v sha256sum >/dev/null 2>&1 || fail "sha256sum is not installed"

for f in "$RELEASE_EXE" "$RELEASE_CHM" "$RELEASE_README" "$SETUP"; do
    [ -f "$f" ] || fail "missing release file: $f"
done
pass "release files exist"

TMP="$(mktemp -d /tmp/jopxp-release-check.XXXXXX)" || fail "cannot create temp folder"
INSTALL="$TMP/installed"
cleanup() {
    rm -rf "$TMP"
}
trap cleanup EXIT

export WINEDEBUG="-all"
WIN_INSTALL="$(winpath "$INSTALL")"

echo "Installing $SETUP silently into a temporary folder..."
timeout 120 wine "$SETUP" /S "/D=$WIN_INSTALL" >/dev/null 2>&1
rc=$?
[ "$rc" -eq 0 ] || fail "setup EXE exited with code $rc"

# The installer may take a moment to finish writing its files.
ready=0
for _ in $(seq 1 60); do
    if [ -f "$INSTALL/JopXP.exe" ] && [ -f "$INSTALL/JopXP.chm" ] &&
       [ -f "$INSTALL/README.md" ] && [ -f "$INSTALL/Uninstall.exe" ] &&
       [ -f "$INSTALL/lang/en.ini" ] && [ -f "$INSTALL/lang/es.ini" ] &&
       [ -f "$INSTALL/lang/fr.ini" ]; then
        ready=1
        break
    fi
    sleep 0.25
done
[ "$ready" -eq 1 ] || fail "setup did not create the installed files"

check_hash() {
    local installed="$1"
    local expected="$2"
    local label="$3"
    [ -f "$installed" ] || fail "installed file missing: $label"
    local got want
    got="$(sha256sum "$installed" | awk '{print $1}')"
    want="$(sha256sum "$expected" | awk '{print $1}')"
    if [ "$got" != "$want" ]; then
        fail "$label hash mismatch: installed=$got release=$want"
    fi
    pass "installed $label matches release ($got)"
}

check_hash "$INSTALL/JopXP.exe" "$RELEASE_EXE" "JopXP.exe"
check_hash "$INSTALL/JopXP.chm" "$RELEASE_CHM" "JopXP.chm"
check_hash "$INSTALL/README.md" "$RELEASE_README" "README.md"
for lang in en es fr; do
    check_hash "$INSTALL/lang/$lang.ini" "lang/$lang.ini" "lang/$lang.ini"
done
[ -f "$INSTALL/Uninstall.exe" ] || fail "Uninstall.exe was not installed"
pass "Uninstall.exe exists"

echo "Running the uninstaller silently..."
timeout 120 wine "$INSTALL/Uninstall.exe" /S >/dev/null 2>&1
rc=$?
[ "$rc" -eq 0 ] || fail "uninstaller exited with code $rc"

removed=0
for _ in $(seq 1 80); do
    if [ ! -e "$INSTALL/JopXP.exe" ] && [ ! -e "$INSTALL/JopXP.chm" ] &&
       [ ! -e "$INSTALL/README.md" ] && [ ! -e "$INSTALL/Uninstall.exe" ] &&
       [ ! -e "$INSTALL/lang/en.ini" ] && [ ! -e "$INSTALL/lang/es.ini" ] &&
       [ ! -e "$INSTALL/lang/fr.ini" ]; then
        removed=1
        break
    fi
    sleep 0.25
done
[ "$removed" -eq 1 ] || fail "uninstaller did not remove the installed files"

for f in JopXP.exe JopXP.chm README.md Uninstall.exe lang/en.ini lang/es.ini lang/fr.ini; do
    [ ! -e "$INSTALL/$f" ] || fail "file remains after uninstall: $f"
done
if [ -d "$INSTALL" ] && [ -n "$(ls -A "$INSTALL" 2>/dev/null)" ]; then
    fail "files remain in install folder after uninstall: $(ls -A "$INSTALL" | tr '\n' ' ')"
fi
pass "uninstaller removed JopXP.exe, JopXP.chm, README.md, lang files, and Uninstall.exe"

echo "RELEASE CHECK PASSED"
