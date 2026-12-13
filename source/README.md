# GBAEmu

A lightweight, portable **Game Boy Advance emulator** written from scratch in **C11 + SDL3**, for Windows. It used to be built only for *The Legend of Zelda: The Minish Cap*; it is now a general GBA emulator: load **any** `.gba` ROM.

> **Note:** No copyrighted ROMs or BIOS files are included. Supply your own legally dumped `.gba` ROM. No external BIOS is needed (built-in HLE BIOS).

## Quick start (portable release)

1. Unzip `GBAEmu_Portable.zip` anywhere.
2. Copy your `.gba` ROMs into the `roms\` folder next to `GBAEmu.exe`.
3. Double-click **`Start_GBAEmu.bat`**, choose **English / Italiano**, then choose your game.
   - `Avvia_MinishCap.bat` (the old Italian launcher, now in English) does the same thing.
4. Or run `GBAEmu.exe` directly: a file picker opens when no ROM is loaded. You can also **drag & drop** a `.gba` file onto the window, or pass it on the command line: `GBAEmu.exe --lang it game.gba`.

Saves are kept per game in the `saves` folder next to `GBAEmu.exe`: `saves\<Game>\<ROM base name>.sav` (EEPROM and Flash), `.srm` (SRAM), `.state` (F5/F8 save state). Saves from older versions next to the ROM are still loaded and migrate on the next save.

## Features

- **ARM7TDMI CPU** (ARM + Thumb) & **HLE BIOS** (no external BIOS file needed)
- **Scanline PPU** (Modes 0–4, affine backgrounds, sprites, windows, alpha blending)
- **DirectSound FIFO A/B** audio via SDL3
- **Automatic save-chip detection**: EEPROM 512 B (6-bit) and 8 KiB (14-bit), SRAM, and 64/128 KiB Flash (including bank switching); `.sav` / `.srm` / `.eep` save import from the settings menu
- **English / Italiano interface** (`--lang en|it`, or first item in the `F1` settings menu; stored in `gba_emu.ini`)
- **Conditioned audio**: DC blocker, anti-alias low-pass and soft limiter remove hum/clipping; the PSG noise divider is corrected (it used to run the LFSR 8x too fast, producing a harsh buzz) and both 8-bit and 16-bit trigger writes are latched so effects do not stick, drone, or disappear
- **Independent volumes**: master, music (DirectSound) and effects (PSG) can be set separately, so the soundtrack can be lowered while weapons/objects stay loud (Link's voice shares the DirectSound channel with the music, so keep Music around 40% rather than 0 to still hear it)
- **Xbox & PlayStation controller support** (switchable button layouts & Analog Stick / D-Pad / Both; RB, RT, LT and Y all press the GBA R button, with a raw-joystick fallback for controllers whose gamepad mapping is incomplete)
- **In-game Settings Menu (`F1`)**: language, aspect ratio (`3:2` / `16:9`), scaling filter (`Sharp/Nearest`, `Smooth/Linear`, `Pixel Art`, `HD 2x/Scale2x`), window scale (`2x`-`8x`), fullscreen (`F11`), audio on/off, master/music/effects volume (`0-100%`), controller layout, movement input, roll buttons, ROM loader, save import, save/load state, pause, reset game, exit, and config saving (`gba_emu.ini`; a legacy `minish_emu.ini` is migrated automatically)

## Controls

- **Keyboard:** Arrow keys / `WASD` (D-Pad), `Z`/`J` (A), `X`/`K` (B), `Q`/`U` (L), `E`/`L`/`R` (R), `Enter` (Start), `Backspace`/`Right Shift` (Select), `Space` (Fast-Forward), `F1` (Settings), `F2` (controller debug overlay), `F11` (Fullscreen), `F5`/`F8` (Save/Load State), `P` (Pause), `M` (Mute), `+`/`-` (master), `[`/`]` (music), `,`/`.` (effects). Volume changes are shown on-screen during gameplay.
- **Controller:** Plug-and-play Xbox / PlayStation via SDL3 Gamepad API; RB, RT, LT and Y press GBA R. **Hold the roll button and a direction at the same time** — while held and moving, the emulator re-emits short fresh R pulses because the game consumes the first press for grabbing objects when standing. Press `F2` to see the detected controller, every button state and the resulting GBA R/L bits if a button seems dead. The F1 menu's "Roll Buttons" row selects which combination is active.
- **Save states:** written per game as `saves\<Game>\<ROM base name>.state`; settings are auto-saved to `gba_emu.ini` on every change and on exit.

## Building from Source (Windows MSYS2 UCRT64)

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-sdl3
cmake -S . -B build -G Ninja
cmake --build build
```

Copy `GBAEmu.exe` together with the DLLs from `build\` (`SDL3.dll`, `libgcc_s_seh-1.dll`, `libwinpthread-1.dll`, `libiconv-2.dll`) to run it without MSYS2 installed.

## Limitations

No external BIOS is needed and no ROMs are bundled. Flash saves are supported on a best-effort basis (standard 64 KiB / 128 KiB command sets); unusual third-party flash chips may not match exactly.

---

# Italiano

**GBAEmu** è un emulatore portatile per **Game Boy Advance** (in precedenza creato solo per *The Minish Cap*, ora è generale: carica qualsiasi ROM `.gba`).

- **Uso rapido:** copia le tue ROM `.gba` nella cartella `roms\` e fai doppio clic su `Start_GBAEmu.bat`; scegli prima la lingua (**English / Italiano**) e poi il gioco. `Avvia_MinishCap.bat` (vecchio nome, ora in inglese) fa la stessa cosa.
- **Lingua:** `--lang en|it`, oppure la prima voce del menu `F1`. La scelta viene salvata in `gba_emu.ini`.
- **Controlli:** frecce/`WASD` = D-Pad, `Z`/`J` = A, `X`/`K` = B, `Q`/`U` = L, `E`/`L` = R, `Invio` = Start, `Backspace` = Select, `Spazio` = ripresa veloce, `F1` = impostazioni, `F11` = schermo intero, `+`/`-` = volume. Controller Xbox/PlayStation supportati: RB/RT premere R e LT (per impostazione predefinita) fa la rotolata.
- **Audio/video:** il menu `F1` ha volume audio 0-100%, muto e filtro scala (Nitido, Morbido, Pixel Art, HD 2x). L'audio usa un filtro anti-rumore e un limitatore per evitare ronzio e distorsione.
- **Salvataggi:** conservati per gioco in `saves\<Gioco>\` (`.sav` EEPROM/Flash, `.srm` SRAM, `.state` per F5/F8); importabili dal menu `F1`.
- Nessuna ROM o BIOS è inclusa: usa solo ROM ottenute legalmente.
