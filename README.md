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

## Requirements

To build from source on Linux:

- `g++-mingw-w64-i686` (32-bit MinGW-w64 C/C++ compiler and `windres`)
- `bash`
- `python3` and `wine` for the tests
- `poppler-utils` for the PDF checks (`pdfinfo`, `pdftoppm`)

On Debian or Ubuntu:

```bash
sudo apt install g++-mingw-w64-i686 wine python3 poppler-utils
```

## Build

Run the build script from the project folder:

```bash
bash scripts/build.sh
```

The result is `dist/JopXP.exe`, a 32-bit Windows executable for Windows XP and later. The build compiles SQLite, md4c, the resources and all C++ sources, and uses `-Wall -Wextra`.

To force a full rebuild:

```bash
FORCE_REBUILD=1 bash scripts/build.sh
```

The build uses `i686-w64-mingw32-gcc`, `i686-w64-mingw32-g++` and `i686-w64-mingw32-windres` by default. You can override them with the `CC`, `CXX` and `RC` environment variables.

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
```

Markdown and rich-text tests:

```bash
i686-w64-mingw32-g++ -municode -O2 -std=gnu++17 -DUNICODE -D_UNICODE \
  -DWINVER=0x0501 -D_WIN32_WINNT=0x0501 -Isrc tests/test_markdown_win.cpp \
  build/obj/markdown.o build/obj/util.o build/obj/md4c.o build/obj/md4c-html.o \
  build/obj/entity.o -o build/test_markdown.exe \
  -lgdiplus -lole32 -luuid -lgdi32 -luser32 -lcrypt32 -ladvapi32 \
  -static -static-libgcc -static-libstdc++
wine build/test_markdown.exe
```

Import/export tests need the interop harness:

```bash
i686-w64-mingw32-g++ -O2 -std=gnu++17 -DUNICODE -D_UNICODE \
  -DWINVER=0x0501 -D_WIN32_WINNT=0x0501 -Isrc tests/interop_harness.cpp \
  build/obj/interop.o build/obj/db.o build/obj/json.o build/obj/crypto.o \
  build/obj/util.o build/obj/markdown.o build/obj/md4c.o build/obj/md4c-html.o \
  build/obj/entity.o build/obj/sqlite3.o -o build/interop_harness.exe \
  -lgdiplus -lole32 -luuid -lcrypt32 -ladvapi32 -lshell32 \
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
- **Layout:** use **View** to switch between **Editor only**, **Split** and **Viewer only**.
- **Collapse panels:** click the small arrow at the top right of the notebooks panel or the note list. To expand a panel again, click the arrow on its narrow rail. You can also use **View > Show sidebar** and **View > Show note list**.
- **Formatting:** use the **Edit** menu, or `Ctrl+B` for bold, `Ctrl+I` for italic and `Ctrl+K` for a link.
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

JopXP can back up the notes database automatically. Open **File > Settings... > Backups** to change the schedule and the number of copies to keep.

- By default, JopXP makes a backup at startup and then once every 24 hours. It keeps the last 10 backups.
- Backups are SQLite files in the `backups` folder inside the data folder.
- Click **Back up now** to make a copy immediately.
- Choose a backup and click **Restore selected...** to restore it. JopXP saves the current database first, then reloads the notes.
- Backups contain notes, notebooks, tags and settings. Attachments stay in the `resources` folder and are not copied into backup files.

### Data folder and profiles

By default the data folder is `%APPDATA%\JopXP` on Windows. You can change it in these ways:

- Add a file named `portable.txt` next to `JopXP.exe`. JopXP then uses `JopXP-data` next to the executable.
- Pass `--data-dir <folder>` or `--data-dir=<folder>` on the command line.
- Set the `JOPXP_DATA_DIR` environment variable.

Use **File > Profile** to create or switch profiles.

## Project layout

- `src/` — application source (Win32 UI, SQLite store, Markdown, sync, crypto, import/export, PDF export)
- `resources/` — icon, manifest and Windows resource script
- `scripts/build.sh` — build script
- `tests/` — Windows test programs, Python test runners and fake sync servers
- `third_party/` — SQLite and md4c

## Notes and limitations

- The app targets Windows XP and later. It was built and tested with MinGW-w64 under Wine, not on real Windows XP hardware.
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
