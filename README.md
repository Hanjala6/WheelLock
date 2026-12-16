# WheelLock

**Fix a flickering mouse scroll wheel on Windows.**
If your wheel jumps back up while you scroll down (or the other way round), WheelLock lets you lock the wheel to one direction with a **double right-click**.

| You do | What happens |
|---|---|
| Open `WheelLock.exe` | A small icon appears in the tray. The mouse still works normally. |
| **Double right-click** | ▼ The wheel scrolls **DOWN only**. Up-scroll glitches are ignored. |
| **Double right-click** again | ▲ The wheel scrolls **UP only**. Down-scroll glitches are ignored. |
| Keep double right-clicking | It keeps switching DOWN ↔ UP |
| Exit (tray icon → *Exit WheelLock*) | The mouse goes back to normal |

A small label near the cursor shows the mode each time it changes, and the tray icon changes colour: grey = normal, green = down only, blue = up only.

## What it does *not* touch

Only the vertical scroll wheel is filtered. Normal clicks, the left and middle buttons, dragging, the side buttons, the horizontal wheel and the keyboard all keep working as usual.
The only change is the **second** click of a double right-click: WheelLock uses it to switch modes, so programs see just one right-click.

If the first right-click opened a normal Windows context menu, WheelLock closes it again. Browsers and some other apps draw their own menus, and those may stay open. Just press **Esc** or click somewhere else.

**Gaming tip:** in games where you right-click very fast in the same spot (RTS/MOBA unit moves), quick right-click pairs will switch the scroll mode. Exit WheelLock while playing those.

Nothing is installed, nothing keeps running after you exit, and it uses no network.

## Download and run

1. Download **[`download/WheelLock.exe`](download/WheelLock.exe)** (click it, then the **Download raw file** button). This is the exact build that passed all the tests below.
   SHA-256: `3fb2d3564c80bab786ba839a7c89d26900aa94ac5949101efd75bf7527802168`
2. Double-click it. Windows 10/11 may show **"Windows protected your PC"** because the app isn't code-signed. Click **More info → Run anyway**.
3. Look for the round icon in the tray (click the **^** arrow by the clock if you can't see it).

**Tray icon:** a left click shows the current mode. A right click opens a menu: *Normal / Down only / Up only / Exit*.

**To stop it:** use *Exit* in the tray menu, or open `WheelLock.exe` again and answer **Yes** to "Stop it now?". `WheelLock.exe --quit` stops it silently (handy for a desktop shortcut).

**To start it with Windows (optional):** press `Win + R`, type `shell:startup`, press Enter, and put a shortcut to `WheelLock.exe` in that folder.

> Note: like any normal app, WheelLock cannot filter scrolling inside windows that run **as administrator** (for example Task Manager) unless you run WheelLock as administrator too.

## Build from source

Requirements: MinGW-w64 (Linux, WSL, macOS or MSYS2) and Python 3 with Pillow (only used to make the icon).

```bash
sudo apt install gcc-mingw-w64-x86-64     # Ubuntu / WSL
./build.sh                                # -> dist/WheelLock.exe
```

Every push is unit-tested and built automatically by GitHub Actions (`.github/workflows/build.yml`). The built exe can be downloaded from the run's *Artifacts*. `download/WheelLock.exe` is the exact build that passed the full test suite.

## Tests

```bash
gcc -o build/test_logic tests/test_logic.c && ./build/test_logic      # decision logic
tests/integration_test.sh                                              # real exe under Wine + Xvfb + xdotool
tests/agent/run_agent_tests.sh                                         # independent adversarial suite
```

Current results: 54/54 logic checks, 28/28 integration checks, 103/103 adversarial checks.

The integration test runs the real `WheelLock.exe` and drives it with simulated mouse input. A probe window records every event a normal app receives, and the test checks that only the right events get through.

## How it works

WheelLock installs a standard Windows low-level mouse hook (`WH_MOUSE_LL`) on its own small thread, which does nothing else.
- `WM_MOUSEWHEEL` with the "wrong" sign is dropped. Everything else is passed on unchanged.
- A second right-button press counts as a double right-click when it comes within your Windows double-click time and a few pixels of the first. The first click must already be released, with no other button pressed in between. That second press and its release are consumed, and the mode switches.
- Windows silently removes a low-level hook that it thinks is too slow. To guard against that, WheelLock re-installs its hook every 30 seconds and after the PC wakes from sleep.

All the decision logic lives in `src/wheel_logic.h` (about 100 lines, no Windows code), so it can be unit-tested anywhere.

## License

MIT
