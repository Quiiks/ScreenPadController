# ScreenPad Controller

A tiny, no-bloat replacement for **ASUS ScreenXpert** on laptops with a **ScreenPad Plus** (the second screen above the keyboard). Made because the official app froze on my ScreenPad at every boot and I had to kill it in Task Manager every single time 😅

![Windows](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D6?logo=windows)
![C++](https://img.shields.io/badge/C%2B%2B-Win32-00599C?logo=cplusplus)
![License](https://img.shields.io/badge/license-MIT-green)
![Size](https://img.shields.io/badge/exe-~390%20KB-blueviolet)

<p align="center"><img src="docs/screenshot.png" width="360" alt="ScreenPad Controller settings panel on the ScreenPad Plus"></p>

> [!WARNING]
> I made this for **ONE** laptop: the **ASUS ROG Zephyrus Duo 15 (GX550LXS)**. That's the only one I own, so it's the only one I tested. It might not work on yours, even if it looks similar. Check the [Compatibility](#-compatibility) section before trying it.

## 🤔 Why?

My Zephyrus Duo 15 has a ScreenPad Plus (3840×1100 touch screen). It's cool, but the official software (ASUS ScreenXpert) is huge: a Windows service, a Store app and about 8 background processes, ~1.1 GB on disk. On my PC its panel got stuck on the ScreenPad at every boot, and the only fix was to kill it in Task Manager. Every. Single. Time.

So I made my own. It does the basic stuff: a small bar on the ScreenPad, brightness, settings, and it stays out of the way.

| | ASUS ScreenXpert | ScreenPad Controller |
|---|---|---|
| Install size | ~1.1 GB (498 MB + 583 MB Store app) | ~390 KB (one exe) |
| Background processes | 8 | 2 (the bar + a tiny helper service) |
| RAM in background | not measured (I removed it first 🙃) | ~4 MB private (bar) + ~2 MB (service) |
| CPU in background | not measured | ~0.02 % |
| Runtime needed | .NET / UWP stuff | nothing (static C++ / Win32) |

(measured on my PC, bar idle, see [my setup](#my-pc))

## 🧩 Compatibility

### ✅ Tested (the only one)

| | |
|---|---|
| Laptop | ASUS ROG Zephyrus Duo 15 (GX550LXS) |
| ScreenPad Plus | 3840×1100 touch screen (monitor ID `BOE085F`), runs at 175 % scaling |
| BIOS | GX550LXS.311 |
| ScreenXpert it replaces | ScreenXpert 3 / ScreenPad Master 4.0.36 |
| ACPI devices used | `0x00050031` (ScreenPad power), `0x00050032` (ScreenPad backlight) |
| OS | Windows 11 Pro (build 26300) |

### My PC

The rest of the setup I tested on, so you can compare the numbers with yours:

| | |
|---|---|
| CPU | Intel Core i9-10980HK (8 cores / 16 threads) |
| GPU | NVIDIA GeForce RTX 2080 Super Max-Q + Intel UHD Graphics |
| RAM | 32 GB DDR4 @ 3200 MT/s (2 sticks) |
| Main screen | 1920×1080 |
| OS | Windows 11 Pro, build 26300 |

Everything in this README (the device IDs, the perf numbers...) comes from this one laptop.

### 🤷 Might work, but NOT tested

ASUS uses the same ScreenPad Plus + ScreenXpert combo on several "Duo" laptops, so in theory these could work too:

- ROG Zephyrus Duo 16 / Duo 15 SE
- ZenBook Pro Duo (UX581, UX582) and ZenBook Duo (UX481, UX482)
- ProArt StudioBook Pro 16 OLED and other ScreenPad Plus models

The app finds the ScreenPad as "the very wide second screen" (width / height ≥ 2.5), and the backlight uses the same ACPI device IDs as the Linux `asus-wmi` driver, so it should adapt. But I really have no idea.

If you try it on something else, please [open an issue](https://github.com/Quiiks/ScreenPadController/issues) and tell me if it worked or not (laptop model + what *Settings › About* shows for the ScreenPad).

### ❌ Won't work (for now)

- **ScreenPad 2.0** (the small screen *inside the touchpad*, 2160×1080): it's not wide enough to be detected as a ScreenPad Plus
- **2024+ ZenBook Duo** (two full-size screens): that's not a ScreenPad, it uses another ASUS app
- Linux / macOS (Windows only)

Use it at your own risk. The helper only reads / writes the two ScreenPad ACPI devices (power and backlight), the same ones ScreenXpert uses. No firmware stuff, no BIOS settings.

## Features

- **a slim bar on the ScreenPad** (left or right side), dark or light theme, works with touch
- **auto-hide**: after 5 / 10 / 30 s without using it, the bar goes away and only a tiny red line stays on the edge. Tap it and the bar is back (or press <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>S</kbd>)
- **real backlight control** from 5 to 100 % (with the helper service), plus 25 / 50 / 75 / 100 % presets
- **turns the ScreenPad on at every boot**, after sleep and at logon (no more black second screen)
- **ScreenPad Plus battery saver**: lower brightness when Windows battery saver is on (same as the official option)
- **Control Center items** you can show / hide / reorder: Brightness, App Navigator (send the active window to the other screen), Task Swap (swap the windows of both screens), ScreenPad desktop, Microphone mute, Keyboard Lock, Mouse Locker, Snipping Tool, Clipboard, Print Screen, Task Groups 1-4
- **Launcher**: pin apps, tap to open them on the ScreenPad at one-third / half / full size
- **Task Groups**: capture your window layout on both screens and restore it later (4 groups)
- **ScreenPad background**, **resolution / refresh rate** (with a 15 s "keep changes?" safety)
- **replaces ScreenXpert**: on first launch it asks once if you want to install the helper and turn off the ASUS ScreenXpert services (one UAC prompt). You can turn them back on anytime in the settings
- starts with Windows by itself (shows up in Task Manager › Startup apps)
- english and french (uses your Windows language by default)

<details>
<summary><b>ScreenXpert settings: what's in, what's not</b></summary>

I went through all 237 strings of the official ScreenPad Plus panel. Here's what this app does with them:

| ScreenXpert setting | Here |
|---|---|
| Brightness | ✅ hardware backlight (helper) or gamma (50-100 %) |
| Background | ✅ image applied to the ScreenPad only |
| Theme (Dark / Light) | ✅ |
| Resolution + refresh rate (60 / 48 Hz) | ✅ all modes of the ScreenPad, 15 s confirmation |
| Custom scaling | ❌ use Windows Settings › Display |
| Customize Control Center | ✅ show / hide / move up |
| Control Center position (Left / Right / Bottom) | ⚠️ left / right only |
| Auto-hide Control Center button | ✅ + the tap-to-show red line |
| App Navigator | ⚠️ sends the active window to the other screen |
| Task Swap, Back to desktop, Microphone | ✅ |
| Keyboard Lock, Mouse Locker | ✅ (<kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>K</kbd> / <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>M</kbd>) |
| Print Screen, Snipping Tool, Clipboard | ✅ |
| Launcher + default app size (⅓ / ½ / full) | ✅ |
| Task Group (capture, 4 groups) | ✅ (no names / colors) |
| ScreenPad Plus battery saver | ✅ |
| Camera toggle | ❌ needs to disable the device (admin) |
| Action Menu, App Switcher, ViewMax, Organizer layouts | ❌ the heavy parts, maybe later |
| Three-finger tap, window flicking, Touch Helper | ❌ |
| Phone call / screen sharing (MyASUS) | ❌ |
| Quick Key, Handwriting, Number Key, AppDeals | ❌ separate ASUS apps, still there |

</details>

## 🧠 How it works

Two small parts, same exe:

```
ScreenPadController.exe            the bar (runs as you, no admin)
        │  named pipe \\.\pipe\ScreenPadHelper  ("B 128", "P 1", "G")
        ▼
ScreenPadController.exe --service  the helper (Windows service, SYSTEM)
        │  WMI  root\WMI : AsusAtkWmi_WMNB.DEVS / DSTS
        ▼
ASUS ACPI  →  ScreenPad power + backlight
```

- The **bar** is plain Win32 + GDI+, drawn by hand (no framework). It only redraws when something changes, so it sits at ~0 % CPU.
- Changing the ScreenPad backlight needs admin rights (it's an ACPI call), that's why ScreenXpert has a service, and why this one has a tiny one too. The bar never runs as admin, it just sends one line to the helper.
- **Without the helper** the app still works: it dims the ScreenPad with a gamma ramp. Windows doesn't allow gamma ramps darker than ~50 %, so you get 50-100 % instead of 5-100 %.

### The ACPI calls (for the curious)

The ScreenPad is driven through the ASUS WMI interface (`AsusAtkWmi_WMNB` in `root\WMI`, admin only):

| Device ID | Read (`DSTS`) | Write (`DEVS`) |
|---|---|---|
| `0x00050031` | `0x0001000X` (bit 16 = present, X = on / off) | `1` = on, `0` = off |
| `0x00050032` | `0x0001..XX` (low byte = backlight) | `0`-`255` = backlight |

You can try it yourself in an **admin** PowerShell:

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

It downloads the latest release into `%LOCALAPPDATA%\Programs\ScreenPadController` and starts it. On first launch it adds itself to Windows startup and asks once if you want to install the helper + turn off ScreenXpert (one UAC prompt). If the helper is already installed, the script updates it too.

Or by hand:

1. Grab `ScreenPadController-win-x64.zip` from the [latest release](https://github.com/Quiiks/ScreenPadController/releases/latest)
2. Unzip it wherever you want (I use `%LOCALAPPDATA%\Programs\ScreenPadController`)
3. Run `ScreenPadController.exe` and say yes to the setup question

When you install the helper, the exe is copied to `C:\Program Files\ScreenPadController` (a SYSTEM service must not run from a folder your user can write to) and the app restarts from there.

The UI is in English or French 🥖 (it follows your Windows language, you can change it in *Settings › System › Language*).

### Requirements

- Windows 10/11 (tested on 11 only)
- A laptop with a ScreenPad Plus (see [Compatibility](#-compatibility))
- Nothing else, no runtime to install

### Build it yourself

You need Visual Studio 2022 or newer (or the Build Tools) with *Desktop development with C++* and a Windows SDK.

```bat
git clone https://github.com/Quiiks/ScreenPadController.git
cd ScreenPadController
build.bat
```

Then run `build\ScreenPadController.exe`.

### Uninstall

In an **admin** PowerShell:

```powershell
& "$env:ProgramFiles\ScreenPadController\ScreenPadController.exe" --asus on      # turn ScreenXpert back on (optional)
& "$env:ProgramFiles\ScreenPadController\ScreenPadController.exe" --uninstall    # remove the helper service
Get-Process ScreenPadController -ErrorAction SilentlyContinue | Stop-Process -Force
Remove-Item "$env:ProgramFiles\ScreenPadController", "$env:LOCALAPPDATA\Programs\ScreenPadController", "$env:APPDATA\ScreenPadController" -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$env:APPDATA\Microsoft\Windows\Start Menu\Programs\Startup\ScreenPad Controller.lnk" -ErrorAction SilentlyContinue
```

## 🕹️ Usage

- Tap an icon in the bar → it does its thing (brightness opens a slider)
- Grid icon → Launcher, gear icon → Settings
- Don't touch the bar for a while → it hides, tap the red line on the edge to get it back
- <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>S</kbd> → show / hide the bar
- <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>M</kbd> → Mouse Locker on / off
- <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>K</kbd> → unlock the keyboard after Keyboard Lock
- In the Launcher: long press (or right click) an app to remove it
- *Settings › About › Quit* to close it

Settings and the log are stored in `%APPDATA%\ScreenPadController` (`settings.ini`, `log.txt`). Every change is saved right away, with a backup copy (`settings.ini.bak`) that is used if the main file is ever missing or damaged.

The app only closes when you choose *Quit*. If it ever crashes, it writes what happened in `log.txt`, puts the ScreenPad back to full brightness and starts again by itself (max 3 times in 2 minutes).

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
├── app.ico         # made by make_icon.ps1
├── build.bat       # finds Visual Studio with vswhere and builds
└── install.ps1     # the one line installer
```

## 🛣️ Roadmap / ideas

- [ ] Organizer: snap the active window to ScreenPad layouts (⅓, ½, ⅔...)
- [ ] ViewMax: stretch a window over both screens
- [ ] Bar at the bottom of the ScreenPad
- [ ] Support the ScreenPad 2.0 (touchpad screen)
- [x] English UI

PRs and issues are welcome! If you have another ScreenPad Plus laptop and want to test, open an issue with your model.

## ❓ FAQ

**Will it work with my laptop?** Maybe! It was only tested on the Zephyrus Duo 15 GX550LXS. See [Compatibility](#-compatibility), and if you try it, open an issue to tell me how it went.

**Brightness only goes down to 50 %?** The helper service isn't installed (or not running). *Settings › System › Hardware backlight › Install*.

**The bar doesn't show up at startup?** Check *Task Manager › Startup apps*: "ScreenPad Controller" must be *Enabled*. You can also run the exe again or press <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>S</kbd>.

**I want ScreenXpert back.** *Settings › System › ASUS ScreenXpert › Turn back on* (or `--asus on`). Note that a driver update from Windows Update / MyASUS can also turn the ASUS services back on by itself.

**Is it safe for my laptop?** It only uses the two ScreenPad ACPI devices that ScreenXpert itself uses (power and backlight). No firmware, no BIOS.

## 🙏 Credits

- The Linux kernel `asus-wmi` driver, where the ScreenPad device IDs are documented
- ASUS for the hardware (this project is not affiliated with ASUS)
- Inspired by all the great READMEs out there ([awesome-readme](https://github.com/matiassingers/awesome-readme) 👀)

## 📄 License

[MIT](LICENSE). Do whatever you want with it, just don't blame me if your ScreenPad starts showing memes.
