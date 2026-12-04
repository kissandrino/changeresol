<p align="center">
  <img src="res/logo.png" alt="ChangeResol Logo" width="128" />
</p>

<h1 align="center">ChangeResol</h1>

## Download

Grab the latest standalone `changeresol.exe` from [GitHub Releases](https://github.com/kissandrino/changeresol/releases/latest) (zero dependencies, static CRT, embedded icon).

Ultra-lightweight native Win32 utility for Windows 10/11 that creates application/game shortcuts which temporarily switch your monitor's resolution & refresh rate on launch, and automatically restore the original display settings when the app closes.

## Features

- **Zero Runtime Overhead**: Written in pure C++20 + Win32 API with static CRT (`/MT`) and zero external dependencies.
  - **0% CPU** while waiting for your game/app (kernel `MsgWaitForMultipleObjects` wait).
  - **< 1–2 MB RAM** active working set (`EmptyWorkingSet` + `/DELAYLOAD` for GUI/COM DLLs).
  - **No console window flash** (`WIN32` subsystem).
- **Safe Display Switching**: Uses non-persistent `CDS_FULLSCREEN` display mode changes validated via `CDS_TEST`. Automatically preserves or selects the highest supported refresh rate (Hz) and restores cleanly on exit, Windows logoff/shutdown (`WM_ENDSESSION`), or startup timeout.
- **Steam & Launcher Support (CS2, etc.)**: Import Steam `.url` shortcuts directly or use `--wait-process cs2.exe` with `steam://rungameid/730`.
- **Anti-Cheat Friendly**: Uses minimal `OpenProcess(SYNCHRONIZE, ...)` only (no memory access or injection), with a low-overhead PID polling fallback if a kernel anti-cheat restricts handle rights.
- **Single Portable Executable**: Run `changeresol.exe` with no arguments to open the native DPI-aware GUI, or pass CLI flags (`--create`, `--run`, `--list-displays`).

---

## Quick Start (CS2 / Steam)

1. Place `changeresol.exe` in a permanent folder (for example `C:\Tools\ChangeResol\changeresol.exe`).
   > **Note:** Created `.lnk` shortcuts point to `changeresol.exe` by its current path—keep it in the same folder.
2. Double-click `changeresol.exe`:
   - Click **Browse...** next to Target and select your Steam `Counter-Strike 2.url` desktop shortcut (or type `steam://rungameid/730` and set **Wait Process** to `cs2.exe`).
   - Pick your **Monitor**, **Resolution** (e.g. `1280 x 960`), **Refresh Rate** (e.g. `240 Hz`), and **Scaling Mode**.
   - Optionally click **Test Resolution (5s)** to preview safely (auto-reverts after 5 seconds).
   - Click **Create Shortcut** to generate the `.lnk` on your Desktop.
3. Launch CS2 from the new shortcut — your resolution switches immediately and reverts automatically as soon as CS2 closes.

---

## CLI Reference

```text
changeresol.exe                        Open configuration GUI
changeresol.exe --list-displays        List monitors and supported modes
changeresol.exe --create <options>     Create a .lnk shortcut
changeresol.exe --run <options>        Switch resolution, run app, restore on exit
```

### Example: Create a CS2 Shortcut via CLI

```powershell
.\changeresol.exe --create `
  --width 1280 --height 960 --hz 240 --scaling stretch `
  --target "steam://rungameid/730" `
  --wait-process "cs2.exe" `
  --output "$HOME\Desktop\CS2 (1280x960).lnk"
```

### Flags

| Flag | Description |
|---|---|
| `--display <name>` | Target monitor device name (e.g. `\\.\DISPLAY1`; defaults to primary) |
| `--width <px>` | Target horizontal resolution |
| `--height <px>` | Target vertical resolution |
| `--hz <rate>` | Target refresh rate in Hz (`0` or omitted = preserve current / highest supported) |
| `--scaling <mode>` | `default`, `stretch`, or `center` |
| `--target <path\|uri>` | Executable path or launcher URI (`steam://`, `com.epicgames.launcher://`, `battlenet://`, `uplay://`, `origin://`, `ea://`, `xbox://`) |
| `--args <string>` | Arguments forwarded to the target application |
| `--workdir <dir>` | Working directory for the target application |
| `--wait-process <exe>` | Process filename to monitor (required for Steam/URI targets, e.g. `cs2.exe`) |
| `--timeout <sec>` | Startup wait timeout in seconds (`1..3600`, default `60`) |
| `--output <path.lnk>` | Output shortcut path (`--create` only) |
| `--icon <path[,idx]>` | Icon file and optional index (`--create` only) |
| `--description <text>` | Shortcut description (`--create` only) |

---

## Building from Source

Requires Visual Studio 2022+ (or Visual Studio Build Tools with MSVC C++ x64), CMake, and Ninja:

```cmd
build.cmd
```

This compiles `build\changeresol.exe` in `Release` mode (`/O1 /GL /LTCG /MT`) and runs the CTest unit test suite (`test_core.exe`).
