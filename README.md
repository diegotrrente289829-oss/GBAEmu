# GBAEmu

A lightweight, portable **Game Boy Advance emulator** written from scratch in **C11 + SDL3**, for Windows. It started as a Minish Cap-only project; it is now a general GBA emulator: load **any** `.gba` ROM.

> **Note:** No copyrighted ROMs or BIOS files are included or required. Supply your own legally dumped `.gba` ROM. The BIOS is emulated with a built-in HLE implementation.

## Quick start (portable release)

1. Download `GBAEmu_Portable.zip` from the Releases page and unzip it anywhere.
2. Copy your `.gba` ROMs into the `roms\` folder next to `GBAEmu.exe`.
3. Double-click **`Start_GBAEmu.bat`**, choose **English / Italiano**, then choose your game.
   - `Avvia_MinishCap.bat` (the old Italian launcher, now in English) does the same thing.
4. Or run `GBAEmu.exe` directly: a file picker opens when no ROM is loaded. You can also **drag & drop** a `.gba` file onto the window, or pass it on the command line: `GBAEmu.exe --lang it game.gba`.

## Saves layout

Battery saves and save states are kept per game in the `saves` folder next to `GBAEmu.exe`, created automatically on first load of each game:

```
saves\
  <Game name>\
    <ROM base name>.sav     EEPROM and Flash battery saves
    <ROM base name>.srm     SRAM battery saves
    <ROM base name>.state   save state (F5 / F8)
```

Saves written by older versions next to the ROM (`.gba.sav` / `.srm` / `.state`) are still loaded and migrate to the per-game folder on the next save. Both `.sav` and `.srm` files from other emulators are accepted (place them next to the ROM with the same base name, or use **F1 > Import Save**); for EEPROM games such as The Minish Cap a `.srm` file is loaded as an EEPROM save (8 KiB image at the start of the file).

## Features

- **ARM7TDMI CPU** (ARM + Thumb) & **HLE BIOS** (no external BIOS file needed), including a GBATEK-accurate model of BIOS read protection
- **Scanline PPU** (Modes 0–4, affine backgrounds, sprites, windows, alpha blending)
- **Audio**: DirectSound FIFO A/B plus PSG channels 1–4 (square, wave, noise) via SDL3
- **Automatic save-chip detection**: EEPROM 512 B (6-bit) and 8 KiB (14-bit), SRAM, and 64/128 KiB Flash (including bank switching); `.sav` / `.srm` / `.eep` save import from the settings menu
- **English / Italiano interface** (`--lang en|it`, or first item in the `F1` settings menu; stored in `gba_emu.ini`)
- **Conditioned audio**: DC blocker, anti-alias low-pass and soft limiter remove hum/clipping
- **Independent volumes**: master, music (DirectSound) and effects (PSG) can be set separately
- **Xbox & PlayStation controller support** (switchable button layouts & Analog Stick / D-Pad / Both; RB, RT, LT and Y all press the GBA R button, with a raw-joystick fallback). Hold a direction and the roll button together to roll in Zelda; while held and moving, the emulator re-emits short fresh R pulses (see `README.txt` in the portable package for details)
- **Minish Cap extras** (detected automatically, Minish Cap only): Easy Mode (heal to full) and Respawn on Death, in the `F1` menu
- **In-game Settings Menu (`F1`)**: language, aspect ratio (`3:2` / `16:9`), scaling filter (`Sharp/Nearest`, `Smooth/Linear`, `Pixel Art`, `HD 2x/Scale2x`), window scale (`2x`-`8x`), fullscreen (`F11`), audio on/off, master/music/effects volume (`0-100%`), controller layout, movement input, roll buttons, ROM loader, save import, save/load state, pause, reset game, exit, and config saving (`gba_emu.ini`; a legacy `minish_emu.ini` is migrated automatically)

## Controls

- **Keyboard:** Arrow keys / `WASD` (D-Pad), `Z`/`J` (A), `X`/`K` (B), `Q`/`U` (L), `E`/`L`/`R` (R), `Enter` (Start), `Backspace`/`Right Shift` (Select), `Space` (Fast-Forward), `F1` (Settings), `F2` (controller debug overlay), `F11` (Fullscreen), `F5`/`F8` (Save/Load State), `P` (Pause), `M` (Mute), `+`/`-` (master), `[`/`]` (music), `,`/`.` (effects).
- **Controller:** Plug-and-play Xbox / PlayStation via the SDL3 Gamepad API. Press `F2` during gameplay to see the detected controller, every button state and the resulting GBA R/L bits if a button seems dead.

## Building from Source (Windows, MSYS2 UCRT64)

From the repository root:

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-sdl3
cmake -S source -B build -G Ninja
cmake --build build
```

Copy `GBAEmu.exe` together with the DLLs produced by the build (`SDL3.dll`, `libgcc_s_seh-1.dll`, `libwinpthread-1.dll`, `libiconv-2.dll`) to run it without MSYS2 installed.

## Compatibility and Limitations

- Extensively tested with *The Legend of Zelda: The Minish Cap* (Europe); any other `.gba` ROM can be loaded, with automatic save-chip detection.
- Flash saves are supported on a best-effort basis (standard 64 KiB / 128 KiB command sets); unusual third-party flash chips may not match exactly, and Flash support is not yet verified against a dumped FireRed image in this tree.
- Save states are a single slot (F5/F8) and are version-locked to the build that wrote them.
- The BIOS is HLE-emulated; no BIOS file is needed or supported.
- Link cable / multiplayer is not implemented (serial is stubbed).

## Debug traces (developers)

Opt-in environment variables enable trace logging (inactive by default): `GBAEMU_PC_TRACE`, `GBAEMU_DEC_TRACE`, `GBAEMU_WATCH_TRACE`, `GBAEMU_INPUT_TRACE`, `GBAEMU_KEY_TRACE`, `GBAEMU_AUDIO_TRACE`, `GBAEMU_EEPROM_TRACE`, with output redirected via `GBAEMU_TRACE_FILE`. Headless test modes (`--headless-frames`, `--load-state`, `--key-script`, `--dump-frame`) are documented in `GBAEmu.exe --help`.

## License

MIT — see [LICENSE](LICENSE). No ROMs or BIOS files are included in this repository or in the release zip; use only ROMs you are legally allowed to dump.

---

# Italiano

**GBAEmu** è un emulatore portatile per **Game Boy Advance** (in precedenza creato solo per *The Minish Cap*, ora è generale: carica qualsiasi ROM `.gba`).

- **Uso rapido:** scarica `GBAEmu_Portable.zip` dai Releases, scompatta la cartella, copia le tue ROM `.gba` nella cartella `roms\` e fai doppio clic su `Start_GBAEmu.bat`; scegli prima la lingua (**English / Italiano**) e poi il gioco. `Avvia_MinishCap.bat` (vecchio nome, ora in inglese) fa la stessa cosa.
- **Salvataggi:** conservati per gioco nella cartella `saves\` accanto a `GBAEmu.exe`, in `saves\<Gioco>\` (`.sav` per EEPROM/Flash, `.srm` per SRAM, `.state` per i salvataggi di stato F5/F8); importabili dal menu `F1`. I salvataggi delle versioni precedenti accanto alla ROM vengono ancora caricati.
- **Lingua:** `--lang en|it`, oppure la prima voce del menu `F1`. La scelta viene salvata in `gba_emu.ini`.
- **Controlli:** frecce/`WASD` = D-Pad, `Z`/`J` = A, `X`/`K` = B, `Q`/`U` = L, `E`/`L` = R, `Invio` = Start, `Backspace` = Select, `Spazio` = ripresa veloce, `F1` = impostazioni, `F11` = schermo intero, `F5`/`F8` = salva/carica stato, `P` = pausa, `M` = muto, `+`/`-` = volume. Controller Xbox/PlayStation supportati: RB, RT, LT e Y premono il tasto R del GBA; per rotolare tieni premuta una direzione insieme al tasto rotolata.
- **Audio/video:** il menu `F1` ha volume audio 0-100%, muto e filtro scala (Nitido, Morbido, Pixel Art, HD 2x). L'audio usa un filtro anti-rumore e un limitatore per evitare ronzio e distorsione.
- **Licenza:** MIT (vedi `LICENSE`). Nessuna ROM o BIOS è inclusa: usa solo ROM ottenute legalmente.
