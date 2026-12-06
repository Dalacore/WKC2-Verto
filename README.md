# WKC2 Verto — White Knight Chronicles II on PC (update 1.01)

A native Windows version of **White Knight Chronicles II** (PS3, BLUS30784) with **update 1.01**, built on
[WK2D's native recompilation](https://github.com/WK2D/White-Knight-Chronicles-2-Recomp) and the
[PS3Recomp SDK](https://github.com/sp00nznet/ps3recomp). No emulator: the game's own code is converted to PC
code on your computer and runs directly, with a Vulkan renderer.

**No game files are included.** You need your own copy of the game and RPCS3. The Setup wizard downloads the
official update 1.01 straight from Sony's own update server, installs it with your RPCS3 and uses RPCS3 to decrypt
the update's executable. The game program is built on your PC from this source and those files; nothing of the
game is in this repository.

## What this adds to WK2D's port

WK2D's public port runs the **v1.00** disc release. This project adds:

| | |
|---|---|
| **Update 1.01** | Built from the 1.01 executable: the title shows Ver.1.01 and the 1.01 content loads. |
| **GeoNet online** | Connects to the community GeoNet server (play.wkcgeo.net) out of the box: sign-in screen with accounts and "remember me" (sign-in over HTTPS), PSN/HTTP for the GeoNet menus. Another server can be set in `geonet-login.ini`. |
| **DLC & Extras** | System > DLC & Extras unlocks the 1.01 items and the DLC (Knight Tickets, hairstyles, colour sets, licences, tickets, the paid GeoRama parts), each category on/off. |
| **PC controls** | Keyboard + mouse with the controller; every action rebindable (F1); mouse on the game's own menus; click to target. |
| **Hotbars** | An FFXIV-style **Cross Hotbar** (controller) and MMO-style **Keyboard Hotbars**, combat-only, with cooldown sweeps; choose each slot's button or key on Combat Setup > Edit Commands. |
| **HUD editor** | Move, resize, hide and fade every part of the HUD (F3). |
| **Graphics** | Internal Resolution up to 2160p (and SSAA beyond), MSAA, SMAA, Field of View, World / NPC Distance, distance fog, shadow quality, bloom, background blur, sharpening, brightness. |
| **Saves** | The PS3 save / load screens (pick a slot, New Data, delete), safe Exit Game that waits for saving, and the **Save Manager** to bring your RPCS3 saves over (and back). |
| **Stability** | Fixes for the combat freeze, the Combat Setup > Equip freeze and vanishing clothes in towns. |
| **Speed** | Much faster rendering and fewer first-time stutters (on an RTX 4090: about 40–47 fps in fights, 42–45 in Balandor), PGO profile included. |
| **Setup wizard** | Step-by-step Setup: downloads update 1.01 from Sony (fingerprint-checked) and installs it with your RPCS3, decrypts the EBOOT with your RPCS3, checks every game file against fingerprints, lays out the game folder and starts the build. |

## What you need

1. **The game:** your own White Knight Chronicles II disc contents (BLUS30784) — for example the game folder RPCS3 uses.
2. **RPCS3:** Setup uses it to install update 1.01 (`rpcs3.exe --headless --installpkg`, no window) and to decrypt
   the update's EBOOT.BIN for you, on a copy (`rpcs3.exe --decrypt`).
3. **Update 1.01:** nothing to do — Setup downloads the official package from Sony's own PS3 update server and
   accepts it only if its size, Sony's SHA-1 and its SHA-256 match. Already installed in RPCS3, or have the `.pkg`?
   Setup uses that instead.
4. **A Windows PC with a Vulkan graphics card**, and for building (once): Git, Python 3.11+, CMake, Ninja and
   Visual Studio 2022 Build Tools with "Desktop development with C++". About 10 GB for the build tools and files, and about 8 GB in the game folder for the game's first-start install.
   Setup checks these and links to each one that is missing.

## Install

1. Download this repository: **Code > Download ZIP** on GitHub, or
   `git clone https://github.com/Dalacore/WKC2-Verto.git`.
2. Double-click **`Setup White Knight Chronicles II.bat`** and follow the wizard:
   - **Game disc** — pick the folder that contains `PS3_GAME`.
   - **Update 1.01** — press **Download update 1.01 from Sony** (or **Use a .pkg I already have**); an update
     already installed in RPCS3 is found automatically.
   - **Decrypt EBOOT** — done automatically with your RPCS3.
   - **Game folder** — where the game goes. On the same drive as your game files it takes almost no space
     (the big archives are hard-linked).
   - **Check files** and **Set up** — every file is checked against fingerprints, then the folder is laid out.
   - **Build** — choose a folder for the build tools and press **Start build**. The first build downloads the
     toolchain (LLVM, Python packages, pinned sources), converts the game code and builds the game; it takes a
     while. When it finishes there is a desktop shortcut **White Knight Chronicles II (PC)**.

The game folder's `README.txt` explains the controls, hotbars, HUD editor, DLC & Extras and GeoNet.

Building by hand (same steps as the Setup wizard's Build page):

```powershell
.\tools\prepare_workspace.ps1 -Workspace D:\wkc2-work
.\tools\build_v101.ps1 -Workspace D:\wkc2-work -GameFolder "D:\Games\White Knight Chronicles II (PC)"
```

## Updates

When a new version is released here, the game's sign-in window says **Update vX.Y is available** with
**What's new** and **Update now...**. Update now closes the game, downloads that release's source from this
repository and rebuilds the game on your PC with your existing build folder (no big downloads again, but the
build takes a while), then installs it. Your saves and settings are kept. Turn the check off with
`update_check=0` in `geonet-login.ini`.

For maintainers: raise `version` in `release.json`, then publish a GitHub Release whose tag is that version with a
`v` in front (`release.json` 1.1.0 → tag `v1.1.0`). The release notes are what players see under What's new. The
updater refuses a release whose `release.json` does not match its tag.

## What's where

| Folder | What it holds |
|---|---|
| `src/core` | Start-up, the player settings, threads and diagnostics |
| `src/render` | The native renderer: geometry, skinning, render commands, graphics settings, the overlay |
| `src/pc` | PC controls: keyboard/mouse, hotbars, the HUD editor, save screens, on-screen keyboard |
| `src/online` | GeoNet: sign-in window, PSN/HTTP, the update check |
| `src/dlc` | DLC & Extras |
| `src/media` | Movies and sound (video/audio decoders, demuxer, JPEG) |
| `player/` | Setup wizard, installer, launcher and updater scripts |
| `save-manager/` | The Save Manager: bring your RPCS3 saves into the PC game, or copy them back |
| `tools/` | The build pipeline (`build_v101.ps1`, `prepare_workspace.ps1`) and its helpers |
| `patches/` | The PS3Recomp SDK patch stack (WK2D's 0001–0136 + this project's 0137–0138) |
| `tests/` | Regression checks (`ctest`) |
| `docs/`, `verification/` | WK2D's documentation and verification records |

## How the build works

- `tools/build_v101.ps1` checks your EBOOT.elf (SHA-256 `a88f20b4…`), applies the SDK patch stack (WK2D's
  `patches/0001–0136` plus `0137` third-party pieces and `0138` this project's runtime changes), converts the PPU
  code, extracts the 24 SPU programs from the 1.01 executable (`tools/extract_spu_v101.py`; they are byte-identical
  to 1.00's), installs WK2D's hooks through a verified 1.00 → 1.01 address map (`tools/map_v101.json`,
  `tools/run_mapped.py`) plus this project's hooks, and builds a Release game with the bundled PGO profile and
  ThinLTO, then runs the regression checks.
- `tools/game_files.json` lists names, sizes and SHA-256 of the game files the build expects — fingerprints only.
- WK2D's own documentation (in `docs/`) describes the recompilation itself.

## GeoNet is online

WKC2 Verto connects to the community GeoNet server, play.wkcgeo.net, out of the box. When the game starts, make an account in the sign-in window (New account...) and GeoNet works the way it did on PS3:

- Your HomeTown — build it, upload its picture, see who visited
- Guilds — create one, join one, approve members, the guild board, rankings, guild settings
- Friends — add by Online ID, friend requests, block list, Locate Friend and travel to their HomeTown
- B-mail — send, receive, lock and delete
- Adventure Log and Message Board — posts, photos and comments
- Online rooms with other players, with room chat and whispers
- Your sign-in goes over HTTPS, and Remember me keeps you signed in on that PC for 30 days. Rather play alone? Press Play Offline.

## Credits and licence

- [WK2D contributors](https://github.com/WK2D/White-Knight-Chronicles-2-Recomp) — the native port this is built on (MIT).
- [Ned Heller / sp00nznet](https://github.com/sp00nznet/ps3recomp) — PS3Recomp SDK (MIT).
- Dear ImGui (MIT), Roboto font (SIL OFL 1.1), SMAA (MIT), AMD FidelityFX FSR 1 (MIT) — see `THIRD_PARTY.md`.
- This project's changes are released under the MIT licence, like WK2D's (`LICENSE`).

White Knight Chronicles is a trademark of its owners. This project is not affiliated with or endorsed by
Level-5 or Sony Interactive Entertainment, and contains none of their files.
