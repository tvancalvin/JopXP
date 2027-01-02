# JopXP 📝🪟

*Joplin, but make it 2001.*

Some people chase the newest hardware. I looked at Windows XP, with its rolling green hill and chunky blue taskbar, and thought, "Yes. This is where I'd like to get some writing done."

There's something peaceful about an older Windows machine. No widgets angling for attention, no news feed, no AI button wanting to "help." Just you, a window, and the faint memory of a startup chime.

There was one problem: I wanted my Joplin notes there too.

So I did the perfectly reasonable thing and started making **JopXP**, a 32-bit Joplin client for **Windows XP, Vista, and 7**.

### The goal

- 🕯️ A relatively distraction-free place to write
- 🗒️ Joplin on the Windows versions time forgot
- 💾 32-bit, because old machines deserve nice things
- 🍄 Room for foraging notes, craft ideas, and 2 a.m. brainstorms

### FAQ

**Why?**
Because I wanted to.

**No, but really, why?**
Fewer distractions. More notes. Maximum Luna theme.

**Should I be using Windows XP in the year of our Lord 2026?**
Carefully! These systems no longer get security updates, so maybe don't take yours on a wild adventure around the internet.

---

*Made by T'Van: forager, DIY crafter, content creator, and apparently now a keeper of vintage operating systems.* 🖖

---

JopXP is a native 32-bit notes app for Windows XP, Vista and 7. It stores notes in SQLite, edits GitHub-flavoured Markdown, and syncs with Joplin-compatible targets. It uses the Win32 API and RichEdit, so it has no browser engine or .NET dependency.

**Status:** 0.3.6 Beta. Download the setup EXE or ZIP from the [v0.3.6-beta release](https://github.com/tvancalvin/JopXP/releases/tag/v0.3.6-beta).

## Screenshots

| ReactOS | Windows XP | LiberNT |
| --- | --- | --- |
| ![JopXP on ReactOS](screenshots/jopxp-reactos.png) | ![JopXP on Windows XP](screenshots/jopxp-windows-xp.png) | ![JopXP on LiberNT](screenshots/jopxp-libernt.png) |

### ReactOS edit views (1920x1080)

| Editor only | Split | Styled |
| --- | --- | --- |
| ![Editor only on ReactOS at 1920x1080](screenshots/jopxp-reactos-editor-1080p.png) | ![Split view on ReactOS at 1920x1080](screenshots/jopxp-reactos-split-1080p.png) | ![Styled view on ReactOS at 1920x1080](screenshots/jopxp-reactos-styled-1080p.png) |

![Distraction-free mode on ReactOS at 1920x1080](screenshots/jopxp-reactos-fullscreen-1080p.png)

### ReactOS at 800x600

| Editor only | Split | Styled |
| --- | --- | --- |
| ![Editor only on ReactOS at 800x600](screenshots/jopxp-reactos-editor-800x600.png) | ![Split view on ReactOS at 800x600](screenshots/jopxp-reactos-split-800x600.png) | ![Styled view on ReactOS at 800x600](screenshots/jopxp-reactos-styled-800x600.png) |

![Distraction-free mode on ReactOS at 800x600](screenshots/jopxp-reactos-fullscreen-800x600.png)

## Requirements

To build from source on Linux:

- `g++-mingw-w64-i686` (32-bit MinGW-w64 C/C++ compiler and `windres`)
- `bash`
- `python3` and `wine` for the tests
- `poppler-utils` for the PDF checks (`pdfinfo`, `pdftoppm`)
- NSIS to build the Windows setup EXE (`nsis` on Debian or Ubuntu; `mingw32-nsis` and `mingw-nsis-base` on Fedora)
- `zip` and `unzip` for release packaging checks

On Debian or Ubuntu:

```bash
sudo apt install g++-mingw-w64-i686 wine python3 poppler-utils nsis
```

## Build

Run the build script from the project folder:

```bash
bash scripts/build.sh
```

The result is `dist/JopXP.exe`, a 32-bit Windows executable for Windows XP and later. The build compiles SQLite, md4c, the resources and all C++ sources, and uses `-Wall -Wextra`. It also copies the localization files to `dist/lang/`. Keep `dist/JopXP.chm` next to `JopXP.exe` so **Help > JopXP Help** and `F1` can open the Windows help file, and keep the `lang` folder next to `JopXP.exe` for translations.

To force a full rebuild:

```bash
FORCE_REBUILD=1 bash scripts/build.sh
```

The build uses `i686-w64-mingw32-gcc`, `i686-w64-mingw32-g++` and `i686-w64-mingw32-windres` by default. You can override them with the `CC`, `CXX` and `RC` environment variables.

To build the Windows setup EXE, run NSIS from the project folder:

```bash
makensis scripts/JopXP.nsi
```

This creates `dist/JopXP-0.3.6-beta-Setup.exe`. It installs `JopXP.exe`, `JopXP.chm`, `README.md` and the `lang` localization files into Program Files, adds Start Menu and desktop shortcuts, and includes an uninstaller. Build the app first so `dist/JopXP.exe`, `dist/JopXP.chm` and `dist/lang/*.ini` exist.

To build and check the release files without changing git or GitHub:

```bash
bash scripts/release.sh --prepare
```

Run `bash scripts/release.sh` to build, package, tag, publish the GitHub release, and push (`--help` lists safe flags such as `--no-push`, `--skip-release`, and `--allow-dirty`).

## Tests

The tests run on Linux with Wine. Some tests start local fake sync servers, so they need free local TCP ports.

Run the tests from the project folder. Build the app first so `build/obj` has the shared object files.

```bash
# PDF export (builds its own test program)
python3 tests/test_printpdf.py

# Local folder, WebDAV and Joplin Server sync
python3 tests/test_sync_run.py

# End-to-end encryption sync
python3 tests/test_e2ee_sync.py

# S3, Dropbox and OneDrive fake servers
python3 tests/test_sync_targets.py

# Joplin crypto interoperability
python3 tests/test_crypto_interop.py

# Full-text search, paging, backups and large attachments
python3 tests/test_backup_search.py

# Styled editor: undo/redo, restyling, formatting undo, large notes
python3 tests/test_styled_editor.py

# Editor line numbers: toggle, all views, saved setting
python3 tests/test_line_numbers.py

# Status bar position and word/character count options
python3 tests/test_status_bar.py

# Hidden theme shortcut/menu state, hidden preview save, sidebar refresh, update backup
python3 tests/test_ui_behaviors.py

# Localization files, loader fallback, live language switch and restart persistence
python3 tests/test_i18n.py

# Core regression tests for review fixes
python3 tests/test_review_fixes.py

# Styled editor long-note benchmark
python3 tests/bench_styled_editor.py

# Long-note save, load and real-paint benchmark
python3 tests/bench_long_note.py

# Release setup check under Wine (install, file hashes, uninstall)
bash scripts/check_release.sh
```

Markdown and rich-text tests:

```bash
i686-w64-mingw32-g++ -municode -O2 -std=gnu++17 -DUNICODE -D_UNICODE \
  -DWINVER=0x0501 -D_WIN32_WINNT=0x0501 -Isrc tests/test_markdown_win.cpp \
  build/obj/markdown.o build/obj/util.o build/obj/util_win32.o build/obj/i18n.o build/obj/md4c.o \
  build/obj/md4c-html.o build/obj/entity.o -o build/test_markdown.exe \
  -lgdiplus -lole32 -luuid -lgdi32 -luser32 -lcrypt32 -ladvapi32 -lshell32 \
  -static -static-libgcc -static-libstdc++
wine build/test_markdown.exe
```

Import/export tests need the interop harness:

```bash
i686-w64-mingw32-g++ -O2 -std=gnu++17 -DUNICODE -D_UNICODE \
  -DWINVER=0x0501 -D_WIN32_WINNT=0x0501 -Isrc tests/interop_harness.cpp \
  build/obj/interop.o build/obj/db.o build/obj/json.o build/obj/crypto.o \
  build/obj/util.o build/obj/util_win32.o build/obj/i18n.o build/obj/http_winhttp.o \
  build/obj/markdown.o build/obj/md4c.o build/obj/md4c-html.o \
  build/obj/entity.o build/obj/sqlite3.o -o build/interop_harness.exe \
  -lgdiplus -lole32 -luuid -lcrypt32 -ladvapi32 -lshell32 -lwinhttp \
  -static -static-libgcc -static-libstdc++
python3 tests/run_interop_tests.py
```

## Usage

Run `dist/JopXP.exe` on Windows, or run it under Wine:

```bash
wine dist/JopXP.exe
```

The first start creates a sample notebook and notes.

### Basic use

- **New note:** `Ctrl+N`, or right-click a notebook and choose **New note**.
- **New notebook or tag:** use the **File** or **Notebook** menu.
- **Search:** `Ctrl+F` or `Ctrl+P`. Search uses a full-text index. It supports words, prefixes, quoted phrases, `title:`, `body:`, `tag:`, `notebook:` and filters such as `is:todo`. Long note lists load in parts as you scroll.
- **Layout:** use **View**, the buttons above the editor, or `Ctrl+1`, `Ctrl+2` and `Ctrl+3` to switch between **Editor only**, **Split** and **Styled**. Use **View > Zoom in / Zoom out / Reset zoom**, `Ctrl++` / `Ctrl+-` / `Ctrl+0`, or `Ctrl+Mouse wheel` to zoom the active view. Use **View > Dark mode** or `Ctrl+Shift+M` to switch between the light and dark themes.
- **Line numbers:** line numbers are on by default in the editor. Use **View > Line numbers** or the **Appearance** page in Settings to show or hide them. JopXP remembers this setting.
- **Status bar:** the status bar shows the cursor line and column position, word and character counts, and notebook totals. Use **View > Status bar: line and column** or **View > Status bar: word and character counts**, or the **Appearance** page in Settings, to show or hide each option. Character counts exclude line breaks. JopXP remembers both settings.
- **Language:** English, Spanish and French are included. Open **File > Settings... > General** and choose a language in the **Language** list. The change applies immediately and is remembered. Translation files are in the `lang` folder next to `JopXP.exe` (`en.ini`, `es.ini`, `fr.ini`). If a file is missing, JopXP shows English. The Windows help file is English only.
- **Styled view:** edit the Markdown source with visual styling. Headings are larger, and bold, italic, strikethrough, code, quotes, links and list markers are styled. The saved text is always plain Markdown.
- **Distraction-free mode:** press `F11` to fill the screen with the note title and current view, with no menus or panels. Press `F2` or right-click to show or hide the formatting icons. Use **View > Distraction-free background** to choose a soft color around the edit surface. Press `F11` or `Esc` to return.
- **Resize and collapse panels:** drag the right edge of the notebooks panel or the note list to change its width. JopXP remembers the widths. Click the small arrow at the top right of a panel or press `Ctrl+Shift+B` / `Ctrl+Shift+L` to collapse or show it.
- **Formatting:** use the **Edit** menu or toolbar, or `Ctrl+B` for bold, `Ctrl+I` for italic and `Ctrl+K` for a link. `Ctrl+Shift+X` is strikethrough, `Ctrl+Shift+C` an inline code snippet, `Ctrl+Shift+Q` quote, `Ctrl+Shift+U` bulleted list, `Ctrl+Shift+O` numbered list, `Ctrl+Shift+T` to-do checkbox, and `Ctrl+Shift+A` attach file. The toolbar has an inline code snippet icon (`</>`) and a code block icon next to it. Formatting changes the Markdown source in every view.
- **Keyboard shortcuts and help:** press `F1` for the Windows help file (`JopXP.chm`), or `Ctrl+F1` for the shortcut list. Other shortcuts include `Alt+Up` / `Alt+Down` for previous or next note, `Ctrl+E` to focus the editor, `Ctrl+,` for settings and `Ctrl+Q` to exit. The help file has the full list.
- **Save:** JopXP saves changes automatically. `Ctrl+S` saves immediately.
- **Attachments:** use **Edit > Attach file...**. Markdown links to resources such as `:/<resource-id>` open the attachment.
- **Trash and conflicts:** use the **Notebook** menu to empty the Trash or resolve sync conflicts.
- **History and properties:** right-click a note, or use the note menu, to open its version history and properties.

### Import and export

Use **File > Import** to import JEX, Markdown files or folders, Joplin RAW folders, Evernote ENEX, HTML folders, plain text folders and unzipped Notion exports.

Use **File > Export** to export JEX, Markdown, HTML pages or the current note as a PDF. **File > Print...** or `Ctrl+Shift+P` prints the current note.

### Sync

1. Open **File > Settings...** and select **Synchronisation**.
2. Choose a target: WebDAV, local folder, Joplin Server / Joplin Cloud, S3-compatible storage, Dropbox or OneDrive.
3. Fill in the fields for that target. For S3, leave the endpoint empty for AWS or enter your provider endpoint. For Dropbox and OneDrive, use your own app registration and refresh token.
4. Click **Test connection** to check the settings.
5. Click **Save**, then click **Sync now** or press `Ctrl+Shift+S`.

Passwords and tokens are stored with Windows DPAPI. Self-signed HTTPS certificates are off by default; enable **Allow self-signed HTTPS certificates** only if you need it.

To encrypt notes and attachments on the sync target, enable **Encrypt notes on the sync target (end-to-end encryption)** and set an encryption password. The first device creates the master key. Other devices need the same sync target and encryption password.

### Backups

JopXP can back up the full profile automatically. Open **File > Settings... > Backups** to change the schedule and the number of copies to keep.

- By default, JopXP makes a backup at startup and then once every 24 hours. It keeps the last 10 backups.
- Backups are SQLite files in the `backups` folder inside the data folder. Each backup has a matching `.resources` folder with its attachments.
- Before the first sync after an app update, JopXP saves a dated copy named `jopxp-pre-sync-YYYYMMDD-HHMMSS.sqlite`. It keeps the last few copies (the same number as **Keep the last backups**).
- Click **Back up now** to make a copy immediately.
- Choose a backup and click **Restore selected...** to restore it. JopXP saves the current profile first, then restores and reloads the notes, notebooks, tags, settings and attachments.
- Backups contain notes, notebooks, tags, settings and attachments. Restoring an older backup without a `.resources` folder leaves the current attachments in place.

### Data folder and profiles

By default the data folder is `%APPDATA%\JopXP` on Windows. You can change it in these ways:

- Add a file named `portable.txt` next to `JopXP.exe`. JopXP then uses `JopXP-data` next to the executable.
- Pass `--data-dir <folder>` or `--data-dir=<folder>` on the command line.
- Set the `JOPXP_DATA_DIR` environment variable.

Use **File > Profile** to create or switch profiles.

## Project layout

- `lang/` — localization files for English (`en.ini`), Spanish (`es.ini`) and French (`fr.ini`)
- `src/core/` — portable core: SQLite store, Markdown, sync, crypto, import/export, utilities (no Windows headers)
- `src/platform/win32/` — Win32 services for the core and UI: files, random bytes, clock, HTTP (WinHTTP), folder picker, print/PDF
- `src/platform/printpdf.h` — platform print/PDF interface
- `src/ui/win32/` — Win32 UI (main window, dialogs, entry point)
- `resources/` — icon, manifest and Windows resource script
- `help/` — Windows HTML Help source (`JopXP.hhp`, HTML pages) and the compiled `JopXP.chm`
- `scripts/build.sh` — build script
- `tests/` — Windows test programs, Python test runners and fake sync servers
- `third_party/` — SQLite and md4c

## Notes and limitations

- The app targets Windows XP and later. The automatic tests run under Wine on Linux. Manual checks passed in VirtualBox on Windows XP Professional SP3, ReactOS 0.4.17, and LiberNT (64-bit debug build). These checks covered Styled undo/redo, paste, cut, delete, toolbar formatting, long notes, upgrade from 0.3.0 to 0.3.1 Beta, uninstall, and reinstall. The app was not tested on physical Windows XP hardware.
- The styling in Styled view is visual only. It does not convert the note to formatted text. Notes are always saved as plain Markdown.
- The help file is compiled with `chmcmd` (from Free Pascal). The Windows help window opens under Wine, but Wine does not show its HTML pages in this test setup; it was not tested on real Windows.
- Cloud sync targets were tested against local fake servers, not live provider accounts.
- Printing and PDF export use the Win32 RichEdit control. Real printer testing was not done.

## Support

JopXP is free and made in my spare time. If you want to support it:

- **Cash App:** send money to [$tvancalvin](https://cash.app/$tvancalvin)
- **Amazon wishlist:** [JopXP wishlist](https://www.amazon.com/hz/wishlist/ls/1COJYG3AO1SXD?ref_=wl_share)

## Third-party code

- SQLite (public domain)
- md4c (MIT license; see `third_party/md4c/LICENSE.md`)

Joplin is a trademark of its respective owners. JopXP is not affiliated with the Joplin project.
