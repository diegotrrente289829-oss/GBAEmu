GBAEmu - Portable Game Boy Advance Emulator
============================================

ENGLISH
-------
1. Unzip this folder anywhere on the PC.
2. Copy your legally dumped .gba ROMs into the "roms" folder.
3. Double-click "Start_GBAEmu.bat".
4. Choose the interface language (1 = English, 2 = Italiano).
5. Choose your game from the numbered list.

You can also run GBAEmu.exe directly, drag & drop a .gba file onto
its window, or use it from the command line:
    GBAEmu.exe --lang en game.gba
    GBAEmu.exe --lang it game.gba

Controls
  Arrow keys / WASD ........ D-Pad
  Z or J ................... A button      X or K ....... B button
  Q or U ................... L button      E, L or R .... R button
  Enter .................... Start         Backspace .... Select
  Space .................... Fast-forward  F1 ........... Settings / Language
  F2 ....................... Controller debug overlay (shows RB / R state)
  F3 ....................... Roll self-test (injects a known-good input)
  F11 ...................... Fullscreen
  F5 / F8 .................. Save / load state
  P / M .................... Pause / mute
  + / - .................... Master volume
  [ / ] .................... Music volume        , / . ....... Effects volume
Xbox / PlayStation controllers are also supported. RB, RT and Y / Triangle
press the GBA R button; LT also presses R by default, so RB, RT, LT or Y
performs the roll in Zelda. Hold the roll button AND a movement direction at
the same time. While you hold the roll button and walk, the emulator re-emits
short fresh R pulses automatically (the game consumes the first press to grab
objects when standing, so a button kept held would otherwise never roll).
If a button seems dead, press F2 DURING GAMEPLAY (not in the menu): the overlay
shows the detected controller name, every button state and the resulting GBA
R/L bits, so you can confirm that RB really reaches the emulator. The F1 menu has "Roll Buttons" to choose
which shoulder/trigger/Y combination is active.
Settings are saved automatically to gba_emu.ini when you change them and when
you quit; the F1 menu also has an explicit "Save Config" entry.

Audio and Video
  The F1 menu has three independent volume controls plus a global mute switch:
    Master Volume  = overall output
    Music Volume   = background music (DirectSound)
    Effects Volume = sound effects (PSG channels)
  Use Music Volume to lower the soundtrack while keeping weapons and other
  effects loud. Short loud sounds (Link's voice) share the DirectSound channel
  with the music, so they are preserved as transients instead of disappearing.
  Note: on the GBA Link's voice is in the DirectSound channel together with
  the music, so lowering Music also lowers his voice: keep it around 40%
  instead of 0 if you want to hear it. Hotkeys: + / - (master), [ / ] (music),
  , / . (effects).
  "Scaling Filter" chooses how the 240x160 image is enlarged:
    Sharp (Nearest) = crisp pixels (default)
    Smooth (Linear) = soft, slightly blurry
    Pixel Art       = SDL sharp pixel-art scaling
    HD 2x (Sharp)   = doubles the resolution and smooths edges (Scale2x)
  "Window Scale" ranges from 2x to 8x; F11 toggles fullscreen.

Battery saves and save states are kept per game in the "saves" folder
next to GBAEmu.exe: saves\<Game>\<same base name as the ROM>.sav (EEPROM
and 64/128 KiB Flash, e.g. Pokemon FireRed), .srm (SRAM) or .state
(save state, F5/F8). One folder is created automatically for each game.
Saves written by older versions next to the ROM (.gba.sav/.srm/.state)
are still loaded and move to the per-game folder on the next save.
Both .sav and .srm files from other emulators are accepted: place them
next to the ROM with the same base name (e.g. "game.sav" or "game.srm"
next to "game.gba") and GBAEmu loads them automatically, or use
F1 > Import Save. For EEPROM games such as The Minish Cap, a .srm file
is also loaded as an EEPROM save (8 KiB image at the start of the file).
No ROMs and no BIOS files are included in this package.

ITALIANO
--------
1. Scompatta questa cartella sul PC.
2. Copia le tue ROM .gba (ottenute legalmente) nella cartella "roms".
3. Fai doppio clic su "Start_GBAEmu.bat".
4. Scegli la lingua dell'interfaccia (1 = English, 2 = Italiano).
5. Scegli il gioco dall'elenco numerato.

Controlli: frecce/WASD = D-Pad, Z/J = A, X/K = B, Q/U = L, E/L/R = R,
Invio = Start, Backspace = Select, Spazio = avanzamento veloce,
F1 = impostazioni/lingua, F2 = debug controller (mostra RB / tasto R),
F11 = schermo intero, F5/F8 = salva/carica stato,
P = pausa, M = disattiva/riattiva audio, + / - = volume generale,
[ / ] = volume musica, , / . = volume effetti.
I controller Xbox/PlayStation sono supportati: RB, RT e Y/Triangolo premere R
del GBA e, per impostazione predefinita, anche LT preme R, cosi' RB, RT, LT o Y
fanno la rotolata in Zelda. Per rotolare tieni premuto il tasto scelto E una
direzione allo stesso tempo. Tenendo premuto il tasto rotolata mentre cammini,
l'emulatore tiene premuto R quasi continuamente e lo rilascia per 2 frame ogni
24: il gioco consuma la prima pressione per afferrare gli oggetti da fermo,
quindi un tasto tenuto premuto non farebbe rotolare. Se un tasto sembra morto,
premi F2 DURANTE IL GIOCO (non nel menu): l'overlay mostra il controller, ogni
tasto e i bit R/L del GBA.
Se un tasto sembra
non funzionare, premi F2: la schermata mostra il controller rilevato, lo stato
di tutti i tasti e i bit R/L del GBA, cosi' puoi verificare che RB arrivi
all'emulatore. Nel menu F1 la voce "Tasti rotolata" permette di scegliere
quali tasti usare (Y e' sempre disponibile come ripiego).
Le impostazioni vengono salvate automaticamente in gba_emu.ini quando le
modifichi e quando esci; il menu F1 ha anche la voce "Salva impostazioni".

Audio e video
  Nel menu F1 trovi tre volumi indipendenti e l'interruttore "Audio" (muto):
    Volume generale = uscita complessiva
    Volume musica   = musica di sottofondo (DirectSound)
    Volume effetti  = effetti sonori (canali PSG)
  Abbassa "Volume musica" per ridurre la colonna sonora lasciando forti armi e
  oggetti. I suoni brevi e forti (la voce di Link) condividono il canale
  DirectSound con la musica, quindi vengono preservati come transitori.
  Nota: sul GBA la voce di Link e' nello stesso canale DirectSound della
  musica, quindi abbassare la musica abbassa anche la voce: tienila intorno al
  40% invece che a 0 se vuoi sentirla. Tasti rapidi: + / - (generale),
  [ / ] (musica), , / . (effetti).
  "Filtro scala" sceglie come ingrandire l'immagine 240x160:
    Nitido (vicini) = pixel netti (predefinito)
    Morbido (lineare) = morbido, leggermente sfocato
    Pixel Art       = scalatura pixel-art netta di SDL
    HD 2x (nitido)  = raddoppia la risoluzione e leviga i bordi (Scale2x)
  "Dimensione finestra" va da 2x a 8x; F11 attiva lo schermo intero.

Salvataggi della batteria e salvataggi di stato sono conservati per
gioco nella cartella "saves" accanto a GBAEmu.exe:
saves\<Gioco>\<stesso nome base della ROM>.sav (EEPROM e Flash
64/128 KiB, es. Pokemon FireRed), .srm (SRAM) o .state (salvataggio
di stato, F5/F8). Per ogni gioco viene creata automaticamente una
cartella. I salvataggi delle versioni precedenti accanto alla ROM
(.gba.sav/.srm/.state) vengono ancora caricati e si spostano nella
cartella del gioco al salvataggio successivo. Sono accettati sia i
file .sav sia i file .srm di altri emulatori: mettili accanto alla
ROM con lo stesso nome base (es. "gioco.srm" accanto a "gioco.gba")
e GBAEmu li carica in automatico, oppure usa F1 > Importa
salvataggio. Per i giochi EEPROM come Minish Cap, anche un file .srm
viene caricato come salvataggio EEPROM.
Nessuna ROM o BIOS e' inclusa in questo pacchetto.
