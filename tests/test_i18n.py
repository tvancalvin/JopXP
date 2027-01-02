#!/usr/bin/env python3
"""Localization tests for the English, Spanish and French language files.

Checks the files against the UI source, runs the loader under Wine, and drives
the app UI to switch languages live and across restarts.
"""
import re
import shutil
import sqlite3
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_styled_editor import OBJ, WineApp, ensure_binaries, run, winpath  # noqa: E402
from test_ui_behaviors import menu_items, menu_text_state, setting_value  # noqa: E402

LANG_DIR = ROOT / "lang"
LANGS = ("en", "es", "fr")
TOP_MENU_KEYS = ("&File", "&Edit", "&View", "&Notebook", "&Help")
SRC_FILES = [
    ROOT / "src" / "ui" / "win32" / "ui.cpp",
    ROOT / "src" / "ui" / "win32" / "dialogs.cpp",
    ROOT / "src" / "ui" / "win32" / "main.cpp",
    ROOT / "src" / "platform" / "win32" / "util_win32.cpp",
]
PLACEHOLDER = re.compile(r"%(?!%)[-+0-9.#]*[diuoxXfFeEgGaAcspn]")
CALL = re.compile(r'i18n::trf?\(\s*L"((?:[^"\\]|\\.)*)"')
ANY_CALL = re.compile(r"i18n::trf?\(")
CMD_SETTINGS = 1007
ID_LANGUAGE = 3042
ID_SAVE = 1
ID_CANCEL = 2


def decode_escapes(raw):
    table = {"n": "\n", "r": "\r", "t": "\t", "\\": "\\", "=": "=", '"': '"', "'": "'"}
    return re.sub(r"\\(.)", lambda m: table.get(m.group(1), m.group(0)), raw, flags=re.S)


def parse_ini(path):
    pairs = []
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        eq = -1
        i = 0
        while i < len(line):
            if line[i] == "\\":
                i += 2
                continue
            if line[i] == "=":
                eq = i
                break
            i += 1
        if eq < 0:
            raise AssertionError(f"{path}: line without '=': {line!r}")
        pairs.append((decode_escapes(line[:eq].strip()), decode_escapes(line[eq + 1:].strip())))
    return pairs


def source_keys():
    keys = []
    for path in SRC_FILES:
        text = path.read_text(encoding="utf-8")
        for m in ANY_CALL.finditer(text):
            if not text[m.end():m.end() + 2].startswith('L"'):
                line = text[:m.start()].count("\n") + 1
                raise AssertionError(f"{path}:{line}: i18n key must be a plain string literal")
        keys.extend(decode_escapes(raw) for raw in CALL.findall(text))
    return keys


def placeholders(text):
    return PLACEHOLDER.findall(text)


def mnemonic(label):
    pos = label.find("&")
    return label[pos + 1].lower() if 0 <= pos < len(label) - 1 else None


def static_checks():
    tables = {}
    for lang in LANGS:
        path = LANG_DIR / f"{lang}.ini"
        assert path.exists(), f"missing language file: {path}"
        pairs = parse_ini(path)
        keys = [k for k, _ in pairs]
        assert len(keys) == len(set(keys)), f"{lang}.ini has duplicate keys"
        tables[lang] = dict(pairs)
        assert all(v.strip() for v in tables[lang].values()), f"{lang}.ini has empty values"
    all_keys = list(tables["en"].keys())
    assert len(all_keys) > 100, f"too few language entries: {len(all_keys)}"
    for lang in ("es", "fr"):
        assert list(tables[lang].keys()) == all_keys, f"{lang}.ini keys differ from en.ini"
        for key in all_keys:
            en = tables["en"][key]
            tr = tables[lang][key]
            assert en == key, f"en.ini value differs from key: {key!r}"
            assert placeholders(tr) == placeholders(en), \
                f"{lang}.ini placeholder mismatch for {key!r}: {tr!r}"
            assert tr.count("\n") == en.count("\n") and tr.count("\t") == en.count("\t"), \
                f"{lang}.ini escape count mismatch for {key!r}: {tr!r}"
        marks = [mnemonic(tables[lang][k]) for k in TOP_MENU_KEYS]
        assert all(marks), f"{lang}.ini top-level menu items need mnemonics: {marks}"
        assert len(set(marks)) == len(marks), f"{lang}.ini duplicate top-level mnemonics: {marks}"
    # Every key in the source must be in the files, and every file key must be used.
    used = set(source_keys())
    file_set = set(all_keys)
    missing = sorted(used - file_set)
    extra = sorted(file_set - used)
    assert not missing, f"source keys missing from lang files: {missing[:10]}"
    assert not extra, f"language keys not used in source: {extra[:10]}"
    # Spot-check translated values.
    new_note = "New note" + chr(9) + "Ctrl+N"
    assert tables["es"][new_note].startswith("Nueva nota")
    assert tables["fr"][new_note].startswith("Nouvelle note")
    assert tables["es"]["Jan"] == "ene"
    assert tables["fr"]["Jan"] == "janv."
    print(f"PASS: language files share {len(all_keys)} keys with matching placeholders, mnemonics and source coverage")


def ensure_build():
    rc, log = run(["bash", "scripts/build.sh"], timeout=300)
    if rc != 0:
        print(log)
        raise SystemExit("build failed")
    ensure_binaries()


def loader_test(tmp):
    src = ROOT / "tests" / "test_i18n_win.cpp"
    exe = tmp / "test_i18n.exe"
    link = [
        "i686-w64-mingw32-g++", "-O2", "-std=gnu++17", "-municode",
        "-DUNICODE", "-D_UNICODE", "-DWINVER=0x0501", "-D_WIN32_WINNT=0x0501",
        "-Isrc", src,
        OBJ / "i18n.o", OBJ / "util.o", OBJ / "util_win32.o",
        "-o", exe,
        "-lole32", "-luuid", "-lgdi32", "-luser32", "-lcrypt32", "-ladvapi32",
        "-lshell32", "-lshlwapi",
        "-static", "-static-libgcc", "-static-libstdc++",
    ]
    rc, log = run(link, timeout=180)
    if rc != 0:
        print(log)
        raise SystemExit("i18n helper compile/link failed")
    data = tmp / "helper-data"
    data.mkdir()
    rc, log = run(["wine", exe, winpath(data)], timeout=180)
    print(log, end="")
    if rc != 0 or "FAIL:" in log or "test_i18n_win: all checks passed" not in log:
        raise SystemExit("i18n helper checks failed")
    print("PASS: loader parsing, escapes, fallback and language switching")


def set_setting(data, key, value):
    con = sqlite3.connect(Path(data) / "database.sqlite", timeout=10)
    try:
        con.execute("INSERT OR REPLACE INTO settings(key,value) VALUES(?,?)", (key, value))
        con.commit()
    finally:
        con.close()


def wait_for(fn, what, timeout=8):
    deadline = time.time() + timeout
    while time.time() < deadline:
        value = fn()
        if value:
            return value
        time.sleep(0.1)
    raise AssertionError(f"timed out waiting for {what}")


def settings_dialog_hwnd(app):
    out = app.u("wins")
    for line in out.splitlines():
        m = re.search(r"win ((?:0x)?[0-9a-fA-F]+) class=JopXPSettings(?: |$)", line)
        if m:
            return m.group(1)
    return None


def open_settings(app):
    app.u("cmd", CMD_SETTINGS)
    return wait_for(lambda: settings_dialog_hwnd(app), "Settings dialog")


def wait_settings_closed(app):
    wait_for(lambda: settings_dialog_hwnd(app) is None, "Settings dialog to close")


def controls(app, hwnd):
    out = app.u("wctl", hwnd)
    result = {}
    for line in out.splitlines():
        m = re.search(r"child \S+ id=(\d+) class=(\S+) text=\"(.*)\" rect=", line)
        if m:
            result[int(m.group(1))] = {"class": m.group(2), "text": m.group(3)}
    return result


def combo_state(app, hwnd):
    out = app.u("wcomboget", hwnd, ID_LANGUAGE)
    m = re.search(r"count=(\d+) sel=(-?\d+)", out)
    if not m:
        raise AssertionError(f"unexpected wcomboget output: {out!r}")
    return int(m.group(1)), int(m.group(2))


def wait_setting(app, key, expected, timeout=10):
    wait_for(lambda: setting_value(app.data, key) == expected, f"{key} = {expected!r}", timeout)


def wait_menu(app, label, timeout=8):
    def check():
        items = menu_items(app)
        return items if menu_text_state(items, label) else None
    return wait_for(check, f"menu item {label!r}", timeout)


def top_labels(items):
    return [it["text"] for it in items if it["depth"] == 0]


def assert_no_load_error(app):
    log = (app.data / "jopxp.log").read_text(errors="replace") if (app.data / "jopxp.log").exists() else ""
    assert "Could not load language files" not in log, "language file load error in log"


def choose_language(app, hwnd, index):
    app.u("wcombosel", hwnd, ID_LANGUAGE, index)
    time.sleep(0.2)
    app.u("wmsg", hwnd, ID_SAVE)
    wait_settings_closed(app)


def ui_checks(tmp):
    profile = tmp / "ui-profile"
    profile.mkdir()
    app = WineApp(base_dir=profile)
    try:
        assert_no_load_error(app)
        items = menu_items(app)
        assert "&File" in top_labels(items) and "&Edit" in top_labels(items)
        assert menu_text_state(items, "New note"), "English New note menu item missing"
        dark = menu_text_state(items, "Dark mode")
        assert dark and dark[0]["checked"] == 0, "English Dark mode menu item missing"
        assert "Light mode" not in [it["text"].split("\t")[0] for it in items]

        hwnd = open_settings(app)
        ctl = controls(app, hwnd)
        assert ID_LANGUAGE in ctl and ctl[ID_LANGUAGE]["class"] == "ComboBox", "language combo missing"
        assert ctl[ID_SAVE]["text"] == "Save", f"English Save button: {ctl.get(ID_SAVE)}"
        assert ctl[ID_CANCEL]["text"] == "Cancel", f"English Cancel button: {ctl.get(ID_CANCEL)}"
        assert ctl[3021]["text"] == "Ask before deleting a note, notebook or tag"
        assert ctl[3054]["text"] == "Back up now"
        count, sel = combo_state(app, hwnd)
        assert (count, sel) == (3, 0), f"English language combo state: {(count, sel)}"

        # Switch to Spanish through the Settings UI.
        choose_language(app, hwnd, 1)
        wait_setting(app, "ui.language", "es")
        items = wait_menu(app, "Nueva nota")
        assert "&Archivo" in top_labels(items) and "&Editar" in top_labels(items), top_labels(items)
        assert menu_text_state(items, "Modo oscuro"), "Spanish Dark mode item missing"
        assert_no_load_error(app)

        # Reopen Settings: controls and saved combo selection are Spanish.
        hwnd = open_settings(app)
        ctl = controls(app, hwnd)
        assert ctl[ID_SAVE]["text"] == "Guardar", f"Spanish Save button: {ctl.get(ID_SAVE)}"
        assert ctl[ID_CANCEL]["text"] == "Cancelar", f"Spanish Cancel button: {ctl.get(ID_CANCEL)}"
        assert ctl[3021]["text"] == "Preguntar antes de eliminar una nota, un cuaderno o una etiqueta"
        assert ctl[3054]["text"] == "Hacer copia ahora"
        count, sel = combo_state(app, hwnd)
        assert (count, sel) == (3, 1), f"Spanish language combo state: {(count, sel)}"
        app.u("wmsg", hwnd, ID_CANCEL)
        wait_settings_closed(app)
    finally:
        app.close()

    # Spanish persists across a restart.
    app = WineApp(base_dir=profile)
    try:
        assert_no_load_error(app)
        items = menu_items(app)
        assert menu_text_state(items, "Nueva nota"), "Spanish did not persist after restart"
        assert "&Archivo" in top_labels(items), top_labels(items)

        # Switch to French through the Settings UI.
        hwnd = open_settings(app)
        count, sel = combo_state(app, hwnd)
        assert (count, sel) == (3, 1), f"restarted Spanish combo state: {(count, sel)}"
        choose_language(app, hwnd, 2)
        wait_setting(app, "ui.language", "fr")
        items = wait_menu(app, "Nouvelle note")
        assert "&Fichier" in top_labels(items) and "&Affichage" in top_labels(items), top_labels(items)
        assert menu_text_state(items, "Mode sombre"), "French Dark mode item missing"
        assert_no_load_error(app)

        hwnd = open_settings(app)
        ctl = controls(app, hwnd)
        assert ctl[ID_SAVE]["text"] == "Enregistrer", f"French Save button: {ctl.get(ID_SAVE)}"
        assert ctl[ID_CANCEL]["text"] == "Annuler", f"French Cancel button: {ctl.get(ID_CANCEL)}"
        assert ctl[3054]["text"] == "Sauvegarder maintenant"
        count, sel = combo_state(app, hwnd)
        assert (count, sel) == (3, 2), f"French language combo state: {(count, sel)}"
        app.u("wmsg", hwnd, ID_CANCEL)
        wait_settings_closed(app)
    finally:
        app.close()

    # French persists across a restart, then switch back to English.
    app = WineApp(base_dir=profile)
    try:
        assert_no_load_error(app)
        items = menu_items(app)
        assert menu_text_state(items, "Nouvelle note"), "French did not persist after restart"
        assert "&Fichier" in top_labels(items), top_labels(items)
        hwnd = open_settings(app)
        assert combo_state(app, hwnd) == (3, 2)
        choose_language(app, hwnd, 0)
        wait_setting(app, "ui.language", "en")
        items = wait_menu(app, "New note")
        assert "&File" in top_labels(items), top_labels(items)
        assert_no_load_error(app)
    finally:
        app.close()

    # An unsupported language code falls back to English without errors.
    set_setting(profile / "data", "ui.language", "de")
    app = WineApp(base_dir=profile)
    try:
        items = menu_items(app)
        assert menu_text_state(items, "New note"), "unknown language did not fall back to English"
        assert "&File" in top_labels(items), top_labels(items)
        hwnd = open_settings(app)
        assert combo_state(app, hwnd) == (3, 0), "unknown language should select English"
        app.u("wmsg", hwnd, ID_CANCEL)
        wait_settings_closed(app)
    finally:
        app.close()

    print("PASS: UI language switch, settings controls, restart persistence and fallback")


def main():
    static_checks()
    ensure_build()
    tmp = Path(tempfile.mkdtemp(prefix="jopxp-i18n-"))
    try:
        loader_test(tmp)
        ui_checks(tmp)
        print("LOCALIZATION TEST PASSED")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
