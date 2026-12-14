# ScreenPad Controller

A tiny app to replace **ASUS ScreenXpert** on laptops with a **ScreenPad Plus** (the second screen above the keyboard). I made it because the official app got stuck on my ScreenPad every time I turned on my PC, and I had to kill it in Task Manager every morning 😅

![Windows](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D6?logo=windows)
![C++](https://img.shields.io/badge/C%2B%2B-Win32-00599C?logo=cplusplus)
![License](https://img.shields.io/badge/license-MIT-green)
![Size](https://img.shields.io/badge/exe-~390%20KB-blueviolet)

<p align="center"><img src="docs/screenshot.png" width="360" alt="ScreenPad Controller settings panel on the ScreenPad Plus"></p>

> [!WARNING]
> I made this for ONE laptop: the **ASUS ROG Zephyrus Duo 15 (GX550LXS)**. It's the only one I have, so it's the only one I tested. It might not work on yours, even if it looks the same. Check the [Compatibility](#-compatibility) section first.

## 🤔 Why?

My Zephyrus Duo 15 has a ScreenPad Plus (3840×1100 touch screen). It's a cool screen, but ScreenXpert is huge for what it does: a Windows service, a Store app and around 8 processes in the background, ~1.1 GB on disk. And on my PC its panel froze on the ScreenPad at every boot.

So I made my own. It does the basic stuff (a small bar on the ScreenPad, brightness, the settings I actually used) and stays out of the way.

| | ASUS ScreenXpert | ScreenPad Controller |
|---|---|---|
| Install size | ~1.1 GB (498 MB + 583 MB Store app) | ~390 KB (one exe) |
| Background processes | 8 | 2 (the bar + a small helper service) |
| RAM in background | didn't measure it (I removed it before thinking about it 🙃) | ~4 MB (bar) + ~2 MB (service) |
| CPU in background | didn't measure it | ~0.02 % |
| Runtime needed | .NET / UWP stuff | nothing, it's plain C++ / Win32 |

(measured on my PC with the bar idle, see [my setup](#my-pc))

## 🧩 Compatibility

### ✅ Tested (the only one)

| | |
|---|---|
| Laptop | ASUS ROG Zephyrus Duo 15 (GX550LXS) |
| ScreenPad Plus | 3840×1100 touch screen (monitor ID `BOE085F`), 175 % scaling |
| BIOS | GX550LXS.311 |
| ScreenXpert it replaces | ScreenXpert 3 / ScreenPad Master 4.0.36 |
| ACPI devices used | `0x00050031` (ScreenPad power), `0x00050032` (ScreenPad backlight) |
| OS | Windows 11 Pro (build 26300) |

### My PC

The rest of my setup, so you can compare the numbers:

| | |
|---|---|
| CPU | Intel Core i9-10980HK (8 cores / 16 threads) |
| GPU | NVIDIA GeForce RTX 2080 Super Max-Q + Intel UHD Graphics |
| RAM | 32 GB DDR4 @ 3200 MT/s (2 sticks) |
| Main screen | 1920×1080 |
| OS | Windows 11 Pro, build 26300 |

All the numbers in this README (device IDs, perf...) come from this one laptop.

### 🤷 Might work, but NOT tested

ASUS puts the same ScreenPad Plus + ScreenXpert combo in a few "Duo" laptops, so these could work too:

- ROG Zephyrus Duo 16 / Duo 15 SE
- ZenBook Pro Duo (UX581, UX582) and ZenBook Duo (UX481, UX482)
- ProArt StudioBook Pro 16 OLED and other ScreenPad Plus models

The app looks for "the very wide second screen" (width / height ≥ 2.5), and the backlight uses the same ACPI IDs as the Linux `asus-wmi` driver, so in theory it adapts. In practice I have no idea.

If you try it on another laptop, please [open an issue](https://github.com/Quiiks/ScreenPadController/issues) and tell me if it worked (your model + what *Settings › About* shows for the ScreenPad). I'll add it to the list.

### ❌ Won't work (for now)

- ScreenPad 2.0, the small screen inside the touchpad (2160×1080): it's not wide enough, the app doesn't see it as a ScreenPad Plus
- the 2024+ ZenBook Duo with two full size screens: that one isn't a ScreenPad, ASUS uses another app for it
- Linux / macOS (Windows only)

Use it at your own risk. The helper only reads and writes the two ScreenPad ACPI devices (power and backlight), the same ones ScreenXpert uses. It doesn't touch the firmware or the BIOS.

## Features

- a slim bar on the ScreenPad (left or right), dark or light theme, works with touch
- auto-hide: after 5, 10 or 30 s without using it the bar goes away and only a thin red line stays on the edge. Tap it and the bar comes back (or <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>S</kbd>)
- real backlight control from 5 to 100 % (with the helper service), with 25 / 50 / 75 / 100 % buttons
- turns the ScreenPad on at boot, after sleep and when you log in, so no more black second screen
- "ScreenPad Plus battery saver" like the official one: lower brightness when Windows battery saver is on
- Control Center items you can show, hide and move: Brightness, App Navigator (sends the active window to the other screen), Task Swap (swaps the windows of both screens), ScreenPad desktop, mic mute, Keyboard Lock, Mouse Locker, Snipping Tool, Clipboard, Print Screen, Task Groups 1-4
- a Launcher: pin apps, tap one and it opens on the ScreenPad at ⅓, ½ or full size
- Task Groups: save where your windows are on both screens and put them back later (4 groups)
- ScreenPad wallpaper, resolution and refresh rate (with a 15 s "keep changes?" in case the screen goes weird)
- replaces ScreenXpert: on first launch it asks you once if you want to install the helper and turn off the ASUS services (one UAC prompt). You can turn them back on in the settings
- starts with Windows by itself (you'll see it in Task Manager › Startup apps)
- saves every setting right away, with a backup copy
- english and french 🥖 (follows your Windows language)

<details>
<summary>ScreenXpert settings: what's in, what's not</summary>

I went through the 237 strings of the official ScreenPad Plus panel to see what it had. Here's where each one ended up:

| ScreenXpert setting | Here |
|---|---|
| Brightness | ✅ hardware backlight (helper) or gamma (50-100 %) |
| Background | ✅ image on the ScreenPad only |
| Theme (Dark / Light) | ✅ |
| Resolution + refresh rate (60 / 48 Hz) | ✅ every mode of the ScreenPad, 15 s confirmation |
| Custom scaling | ❌ use Windows Settings › Display |
| Customize Control Center | ✅ show / hide / move up |
| Control Center position (Left / Right / Bottom) | ⚠️ left / right only |
| Auto-hide Control Center button | ✅ + the red line you tap |
| App Navigator | ⚠️ simpler: sends the active window to the other screen |
| Task Swap, Back to desktop, Microphone | ✅ |
| Keyboard Lock, Mouse Locker | ✅ (<kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>K</kbd> / <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>M</kbd>) |
| Print Screen, Snipping Tool, Clipboard | ✅ |
| Launcher + default app size (⅓ / ½ / full) | ✅ |
| Task Group (capture, 4 groups) | ✅ (no names or colors) |
| ScreenPad Plus battery saver | ✅ |
| Camera toggle | ❌ needs to disable the device as admin |
| Action Menu, App Switcher, ViewMax, Organizer layouts | ❌ the heavy stuff, maybe later |
| Three-finger tap, window flicking, Touch Helper | ❌ |
| Phone call / screen sharing (MyASUS) | ❌ |
| Quick Key, Handwriting, Number Key, AppDeals | ❌ those are separate ASUS apps, they're still installed |

</details>

## 🧠 How it works

It's the same exe running two times:

```
ScreenPadController.exe            the bar (runs as you, no admin)
        │  named pipe \\.\pipe\ScreenPadHelper  ("B 128", "P 1", "G")
        ▼
ScreenPadController.exe --service  the helper (Windows service, SYSTEM)
        │  WMI  root\WMI : AsusAtkWmi_WMNB.DEVS / DSTS
        ▼
ASUS ACPI  →  ScreenPad power + backlight
```

The bar is plain Win32 + GDI+, I draw everything myself (no framework). It only redraws when something changes, that's why it sits at ~0 % CPU.

Changing the backlight is an ACPI call and Windows only lets admins do it. That's why ScreenXpert has a service, and why this one has a small one too. The bar never runs as admin, it just sends one line to the helper.

Without the helper the app still works, it dims the ScreenPad with a gamma ramp instead. Windows doesn't accept gamma ramps darker than ~50 % (found that out the hard way), so you get 50-100 % instead of 5-100 %.

### The ACPI calls (for the curious)

The ScreenPad goes through the ASUS WMI interface (`AsusAtkWmi_WMNB` in `root\WMI`, admin only):

| Device ID | Read (`DSTS`) | Write (`DEVS`) |
|---|---|---|
| `0x00050031` | `0x0001000X` (bit 16 = present, X = on / off) | `1` = on, `0` = off |
| `0x00050032` | `0x0001..XX` (low byte = backlight) | `0`-`255` = backlight |

You can try it yourself in an admin PowerShell:

```powershell
$i = Get-CimInstance -Namespace root/wmi -ClassName AsusAtkWmi_WMNB
Invoke-CimMethod -InputObject $i -MethodName DSTS -Arguments @{ Device_ID = [uint32]0x00050032 }
```

## 📦 Install

### Download

One line install / update (paste it in PowerShell):

```powershell
irm https://raw.githubusercontent.com/Quiiks/ScreenPadController/main/install.ps1 | iex
```

It downloads the latest release into `%LOCALAPPDATA%\Programs\ScreenPadController` and starts it. On first launch it adds itself to Windows startup and asks you once about the helper + turning off ScreenXpert (one UAC prompt). If the helper is already installed, the script updates it too.

Or by hand:

1. Grab `ScreenPadController-win-x64.zip` from the [latest release](https://github.com/Quiiks/ScreenPadController/releases/latest)
2. Unzip it wherever you want (I use `%LOCALAPPDATA%\Programs\ScreenPadController`)
3. Run `ScreenPadController.exe` and say yes to the setup question

When you install the helper, the exe gets copied to `C:\Program Files\ScreenPadController` and the app restarts from there. A service running as SYSTEM shouldn't run from a folder your normal user can write to, that's why.

### Requirements

- Windows 10/11 (I only tested 11)
- A laptop with a ScreenPad Plus (see [Compatibility](#-compatibility))
- That's it, no runtime to install

### Build it yourself

You need Visual Studio 2022 or newer (or just the Build Tools) with *Desktop development with C++* and a Windows SDK.

```bat
git clone https://github.com/Quiiks/ScreenPadController.git
cd ScreenPadController
build.bat
```

Then run `build\ScreenPadController.exe`.

### Uninstall

In an admin PowerShell:

```powershell
& "$env:ProgramFiles\ScreenPadController\ScreenPadController.exe" --asus on      # turn ScreenXpert back on (optional)
& "$env:ProgramFiles\ScreenPadController\ScreenPadController.exe" --uninstall    # remove the helper service
Get-Process ScreenPadController -ErrorAction SilentlyContinue | Stop-Process -Force
Remove-Item "$env:ProgramFiles\ScreenPadController", "$env:LOCALAPPDATA\Programs\ScreenPadController", "$env:APPDATA\ScreenPadController" -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$env:APPDATA\Microsoft\Windows\Start Menu\Programs\Startup\ScreenPad Controller.lnk" -ErrorAction SilentlyContinue
```

## 🕹️ Usage

- Tap an icon in the bar and it does its thing (brightness opens a slider)
- Grid icon = Launcher, gear icon = Settings
- If you don't touch the bar for a while it hides, tap the red line on the edge to get it back
- <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>S</kbd> shows / hides the bar
- <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>M</kbd> turns Mouse Locker on / off
- <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>K</kbd> unlocks the keyboard after Keyboard Lock
- In the Launcher, long press (or right click) an app to remove it
- To close it: *Settings › About › Quit*

Settings and the log are in `%APPDATA%\ScreenPadController` (`settings.ini`, `log.txt`). Every change is saved right away, and there's a backup copy (`settings.ini.bak`) that gets used if the main file is missing or broken.

The app only closes when you hit *Quit*. If it ever crashes, it writes what happened in `log.txt`, puts the ScreenPad back to full brightness and restarts by itself (3 times max in 2 minutes).

### Command line

```
ScreenPadController.exe                  # the bar
ScreenPadController.exe --setup          # (admin) install the helper + turn off ScreenXpert
ScreenPadController.exe --install        # (admin) install / update the helper only
ScreenPadController.exe --uninstall      # (admin) remove the helper
ScreenPadController.exe --asus off|on    # (admin) turn the ASUS ScreenXpert services off / on
```

## 🗂️ Project structure

```
ScreenPadController/
├── main.cpp        # everything: bar + panels, helper service, ACPI / WMI, settings
├── app.rc          # icon, manifest, version info
├── app.manifest    # per-monitor DPI aware, asInvoker
├── app.ico         # made with make_icon.ps1
├── build.bat       # finds Visual Studio with vswhere and builds
└── install.ps1     # the one line installer
```

Yes, it's all in one big `main.cpp`. I'll split it someday 🙃

## 🛣️ Roadmap / ideas

- [x] Organizer: snap the active window to ScreenPad layouts (⅓, ½, ⅔...)
- [x] Action menu: drag a window and drop it on a zone of the ScreenPad
- [ ] ViewMax: stretch a window over both screens
- [ ] Bar at the bottom of the ScreenPad
- [ ] Support the ScreenPad 2.0 (the touchpad one)
- [ ] Split main.cpp into a few files
- [x] English UI

PRs and issues are welcome! If you have another ScreenPad Plus laptop and want to test, open an issue with your model.

## ❓ FAQ

**Will it work on my laptop?** Maybe! I only tested the Zephyrus Duo 15 GX550LXS. Check [Compatibility](#-compatibility), and if you try it, open an issue to tell me how it went.

**Brightness only goes down to 50 %?** The helper isn't installed or isn't running. Go to *Settings › System › Hardware backlight › Install*.

**The bar doesn't show up at startup?** Look in *Task Manager › Startup apps*, "ScreenPad Controller" has to be *Enabled*. You can also run the exe again or press <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>S</kbd>.

**I want ScreenXpert back.** *Settings › System › ASUS ScreenXpert › Turn back on* (or `--asus on`). Heads up: a driver update from Windows Update or MyASUS can also turn the ASUS services back on by itself.

**Is it safe for my laptop?** It only uses the two ScreenPad ACPI devices that ScreenXpert uses too (power and backlight). No firmware, no BIOS.

## 🙏 Credits

- the Linux kernel `asus-wmi` driver, that's where I found the ScreenPad device IDs
- ASUS for the hardware (this project is not affiliated with ASUS)
- all the nice READMEs out there that I copied the style from ([awesome-readme](https://github.com/matiassingers/awesome-readme) 👀)

## 📄 License

[MIT](LICENSE). Do whatever you want with it, just don't blame me if your ScreenPad starts showing memes.
