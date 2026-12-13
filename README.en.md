<p align="center">
  <img src="./assets/banner-en.png" alt="GTA VI Online Music Player · NetEase + QQ Music" width="100%" />
</p>

<p align="center">
  <a href="./README.md">简体中文</a> · <strong>English</strong>
</p>

---

> **Note:** the Chinese [README](./README.md) is the primary and most up-to-date document. This English page covers the essentials only.

I wanted to cruise around in GTA VI listening to my own playlists without keeping the desktop app running in the background or installing the full Kerosene menu stack—so I put together this standalone car radio plugin.

The idea started from [spotify-radio-kerosene](https://github.com/Yannam-Builds/spotify-radio-kerosene), then ended up as a ground-up rewrite: no Kerosene dependency at all, just a lightweight `ViceHook.dll` hook. It talks directly to the music service, plays audio natively via Windows Media Foundation (`MFPlay`), and hosts a tiny local web page (`127.0.0.1:16380`) so you can scan a QR code with your phone once and keep the cookie saved locally.

**Both NetEase Cloud Music and QQ Music are supported.** Switch between them from the in-game menu or the web console at any time; each keeps its own login state.

> Current version **v0.3.5** · Community group **914538555** (QQ, Chinese)

## What it does

- **Two providers, hot-switchable**: NetEase Cloud Music and QQ Music, switchable without restarting the game. Switching to a provider you haven't logged into yet opens the QR page automatically.
- **Local web QR login with saved cookie**: A dark local web console bound strictly to `127.0.0.1:16380`, with offline-generated QR codes. Scan once and the cookie is stored locally. A manual cookie paste box is there in case QR login acts up.
- **Your library, right in the car**: Daily Recommendations, Personal FM (auto-refills), your created and subscribed playlists (including Liked Songs), Top/New/Rising charts, plus live track search. Charts load in full, no artificial cap.
- **Hooks into the in-game radio**: Switch the vanilla radio to **off** while in a vehicle and playback starts; switching back or leaving the vehicle pauses it. Can be disabled in the menu.
- **In-game Chinese menu + now-playing card + lyrics**: Press `F5` (or the gamepad combo) for the built-in menu—playlist switching, volume, quality (128k / 320k / FLAC), card position and scale. A translucent card with cover art appears when the track changes, with three-line lyrics inside the card or a standalone lyrics panel, translation included.
- **Configurable gamepad hotkey**: `RB + D-pad Left` by default; rebind it to any single button or two-button combo, or turn it off entirely, so it doesn't collide with other mods.
- **Lightweight**: No Kerosene required, no desktop client required. Verified to coexist with MenyooDX12, weather fixes and frame-generation tools.

## Installation

1. Make sure `ViceHook.dll` is already present in the launcher root (the folder that contains `mods\`). Kerosene is **not** required.
2. Download the latest archive from [Releases](../../releases).
3. Extract it into the launcher root:

```text
<launcher root>\
├── xinput1_4.dll              ← skip if you already have one, do not overwrite
├── 电台网页控制台.cmd
└── mods\
    ├── ViceHook.dll
    ├── NetEaseRadio.asi
    └── NetEaseRadio\
        └── NetEaseRadioWeb.exe
```

Vodka 0.7.0 MG ships its own `xinput1_4.dll`—leave it alone. On launchers without that file, copy it from the archive; it is the injection proxy ViceHook relies on.

## First login

Either before launching the game (double-click `电台网页控制台.cmd`, scan with your phone) or from inside the game (`F5` → first menu entry). Cookies are stored locally in `mods\NetEaseRadio\` as `cookie.txt` (NetEase) and `cookie_qq.txt` (QQ Music) and are never uploaded anywhere.

## Hotkeys and gamepad

| Action | Keyboard | Gamepad (default) |
| --- | --- | --- |
| Open / close the in-game menu | `F5` | `RB + D-pad Left` (rebindable) |
| Move / adjust inside the menu | Arrow keys or numpad `8/2/4/6` | D-pad |
| Confirm / back | `Enter` / `Backspace` | `A` / `B` |
| Play / pause | `Alt + P` | Hold `R3 + D-pad Up` in a vehicle |
| Next / previous | `Alt + →` / `Alt + ←` | Hold `R3 + D-pad Right / Left` |

To rebind the gamepad menu key: `F5` → *Vehicle integration · Gamepad · Hotkeys* → select the entry, press Enter, then press the button(s) you want. Release to save, `B` to cancel. Single buttons can't be `A` / `B` / D-pad (the menu needs those), so pair them with a shoulder button instead.

## Known limitations

- **QQ Music paywall**: on a non-VIP account the vast majority of popular tracks return a server-side "membership required" error. This is a platform restriction that cannot be worked around client-side—only 2 of the top 50 chart tracks were playable in testing. Use NetEase if you want full coverage.
- **VIP / region-locked tracks** are skipped automatically, in line with whatever your own account is entitled to. Nothing is unlocked or bypassed.
- **Troubleshooting**: check `mods\NetEaseRadio\NetEaseRadio.log`. Every line is timestamped and the startup snapshot records version, OS, quality, volume and hotkey config.

## Building from source

Windows with `llvm-mingw` (UCRT x86_64)—no Visual Studio needed:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build_mingw.ps1 -MingwRoot "D:\tools\llvm-mingw-ucrt-x86_64"
```

Outputs land in `dist\`, statically linked against the C++ runtime.

## Credits and license

- Original idea and card inspiration: [spotify-radio-kerosene](https://github.com/Yannam-Builds/spotify-radio-kerosene) by Pranav (MIT).
- Bundled components: [ViceHook SDK](https://github.com/ACDevkit/Kerosene) (MIT; native tables CC BY 4.0), [Project Nayuki QR-Code-generator](https://github.com/nayuki/QR-Code-generator) (MIT), [nlohmann/json](https://github.com/nlohmann/json) (MIT). See [THIRD_PARTY_NOTICES.md](./THIRD_PARTY_NOTICES.md).
- This repository is released under the [MIT License](./LICENSE). GTA VI, NetEase Cloud Music and QQ Music trademarks belong to their respective owners; this is a personal hobby mod, not affiliated with Rockstar Games, Take-Two, NetEase or Tencent.
