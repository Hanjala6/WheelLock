# WheelLock

**Fix a flickering mouse scroll wheel on Windows.**
If your wheel jumps back up while you scroll down, or scrolls too far one moment and too little the next, WheelLock fixes it in two ways:
- It locks the wheel to one direction.
- It makes every scroll step the same size.

| You do | What happens |
|---|---|
| Open `WheelLock.exe` | A small icon appears in the tray. The mouse still works normally. |
| **Double left-click** | ▼ The wheel scrolls **DOWN only**, in equal steps. |
| **Double left-click** again | ▲ The wheel scrolls **UP only**, in equal steps. |
| Keep double-clicking | It keeps switching DOWN ↔ UP (at most once per second). |
| Tray icon → *Exit WheelLock* | The mouse goes back to normal. |

Your double-clicks still work as usual: WheelLock only *watches* them, it doesn't block them.
This also means that **every** double-click switches the direction, including ones that open a file or select a word. If that gets in the way, choose *Double RIGHT-click* in Settings.

A small label near the cursor shows the mode each time it changes. The tray icon also changes colour: grey = normal, green = down only, blue = up only.

## Settings

Left-click the tray icon (or run `WheelLock.exe` again) to open **Settings**. Changes apply immediately and are remembered.

| Setting | What it does |
|---|---|
| **Switch scroll mode with** | *Double LEFT-click* (default): both clicks still reach your apps. *Double RIGHT-click*: the 2nd right-click is used up, and a context menu opened by the 1st one is closed again. |
| **Fixed scroll amount** | While locked, each step scrolls exactly the same distance, no matter how many glitchy signals the wheel sends. |
| **Amount per step** | Step size in wheel notches. A label shows roughly how much of the screen that is in Chrome/Edge. |
| **Standard (≈ 4/5 of the screen)** | Sets the step so one scroll moves about 4/5 of the screen. |
| **Delay between steps** | Extra wheel input inside this time is ignored, so one roll = one step and nothing doubles up. Rolling continuously gives one step per delay, which is a steady speed. *Off* = no delay. |
| **Mode now** | Normal / Down only / Up only. |

Normal mode is never changed: fixed steps and the delay apply only while the wheel is locked to Down or Up. **Ctrl/Shift/Alt + wheel** (zooming, sideways scrolling) is always passed through untouched.

## What it does *not* touch

Only the vertical scroll wheel is changed. Clicks, dragging, the side buttons, the horizontal wheel and the keyboard all keep working as usual.
With the right-click trigger, the only change is the **second** click of a double right-click, which WheelLock uses to switch modes. Some apps (browsers, for example) draw their own context menus, and those may stay open after a right-click switch: just press **Esc**.

**Gaming tip:** if you click very fast in games, quick click pairs will switch the scroll mode. Exit WheelLock while playing those.

Nothing is installed, nothing keeps running after you exit, and it uses no network. Settings are stored in `HKEY_CURRENT_USER\Software\WheelLock`.

## Download and run

1. Download **[`download/WheelLock.exe`](download/WheelLock.exe)** (click it, then the **Download raw file** button). This is the exact build that passed all the tests below.
2. Double-click it. Windows 10/11 may show **"Windows protected your PC"** because the app isn't code-signed. Click **More info → Run anyway**.
3. Settings opens on the first run. After that, look for the round icon in the tray (click the **^** arrow by the clock if you can't see it).

**Tray icon:** a left click opens Settings. A right click opens a menu: *Settings / Normal / Down only / Up only / Exit*.

**To stop it:** use *Exit* in the tray menu or the *Exit WheelLock* button in Settings. `WheelLock.exe --quit` stops it silently (handy for a desktop shortcut).

**To start it with Windows (optional):** press `Win + R`, type `shell:startup`, press Enter, and put a shortcut to `WheelLock.exe` in that folder.

> Note: like any normal app, WheelLock cannot change scrolling inside windows that run **as administrator** (for example Task Manager) unless you run WheelLock as administrator too.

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

Current results: 95/95 logic checks, 52/52 integration checks, 104/104 + 93/93 independent adversarial checks.

The integration test runs the real `WheelLock.exe` and drives it with simulated mouse input. A probe window records every event a normal app receives, and the test checks that only the right events get through.

## How it works

WheelLock installs a standard Windows low-level mouse hook (`WH_MOUSE_LL`) on its own small thread, which does nothing else.
- While locked, `WM_MOUSEWHEEL` with the "wrong" sign is dropped.
- Right-way events that come sooner than the delay after the last accepted one are dropped too.
- With *Fixed scroll amount*, the accepted event is replaced by a fixed number of standard wheel notches, injected with a private tag so WheelLock lets them through.
- A double-click is detected with your Windows double-click time and distance. The first click must already be released, and no other button may be pressed in between. After a switch, no new switch can happen for 1 second.
- Windows silently removes a low-level hook that it thinks is too slow. To guard against that, WheelLock re-installs its hook every 30 seconds and after the PC wakes from sleep.

All the decision logic lives in `src/wheel_logic.h` (no Windows code), so it can be unit-tested anywhere.

## License

MIT
