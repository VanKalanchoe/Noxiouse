# Music Studio (Nox Studio) Plan -- 2026-12

A music studio for game sounds and music, built on NoxUI, NoxAudio and NoxCore and kept separate from the engine (its own program,
its own repository once it exists). Design concepts A-E (arrangement + piano roll, patterns, shared parts, graph + mixer + Nox
exporters, instrument panels) were made on 2026-12-18; the user picked concept D with dials on the nodes (a hybrid: the main dials on
the node, a panel with the instrument's drawing and Advanced settings in the docked editor).

Everything that makes sound lives in NoxAudio, so the engine and the studio use the same code.

## Steps

| Step | What | Status |
|---|---|---|
| S1 | Flute node (STK physical model), sample-exact `FireParameter`, built-in instruments as audio graphs (Flute, Square Lead, Pulse 25, Triangle Bass, chip drums), `RenderSong`, MIDI import / export (TinyMidiLoader), WAV, demo songs, NoxSongRender tool, music tests; then Soft Pad and Glass Bell instruments and the original Nox Boot start-up sound | **Built 2026-12-18** (NoxAudio `fa5e07c`): music tests pass on Linux (GCC), files compile with Clang, demos render. Not tested: Windows build, NoxAudioTest as a whole (needs Steam Audio), the Flute node in NoxEditor. **NoxSongRender removed 2026-12-18** (NoxAudio `9e208d1`, option `NOXAUDIO_BUILD_TOOLS` gone): NoxStudio (S5 part 1) opens, plays and exports the songs; NoxAudio builds alone and NoxAudioTest passes on Linux after the removal |
| S2 | SoundFont instrument (TinySoundFont `tsf.h`, MIT): piano and the General MIDI set from an `.sf2` / `.sf3` the user picks | Not started |
| S3 | Note Clip (a piano roll as a node), Step Sequencer and Drum Kit nodes; Mixer node with dB faders and Mute / Solo per input | Not started |
| S4 | More STK instruments: Clarinet, Saxofony, Brass, Bowed, StifKarp (plucked string / guitar), Sitar, Mandolin, ModalBar, FM (Rhodey, Wurley, BeeThree, TubeBell) | Not started |
| S5 | The studio program: arrangement, docked piano roll, instrument panels with dials, mixer, export for Nox (`.naudiograph`, `.nmixer`, OGG, `.nsong`) and WAV / FLAC / MIDI | **Part 1 built 2026-12-18** in its own repository VanKalanchoe/NoxStudio (`2e90420`; NoxUI and NoxAudio as submodules): the first window -- File menu (Open MIDI, Open Demo, Export WAV / MIDI), transport (play, stop, loop, time, bar, tempo, master meter), a row per track (instrument drop-down, Mute, Solo, Gain and Pan knobs, meter, the notes over time), drag and drop of `.mid`. Each track is a stem rendered with `RenderSong` (`OnlyTrack`, `UnityTrackMix`, NoxAudio `dc886fa`), mixed live on the audio thread; NoxUI `UIRotaryKnob` got `FormatValue` / `Radius` / Ctrl+click reset / Shift fine drag (NoxUI `8bb12fd`). Tested: NoxStudioTests through its CMake on Linux, the window rendered headless (CPU rasterizer). Fix after the user's first Windows build: configuring failed with "No target SDL3::SDL3" (NoxUI finds SDL3 in its own folder; NoxStudio now calls `find_package(SDL3)` itself, NoxStudio `6889866`); the user confirmed it builds on Windows. Not tested yet: the program on a GPU and an audio device. **Fix after the user's test (2026-12-18): the first window was a track list, not concept D** ("you literally gave me a different UI than the concept art"); **part 2 built 2026-12-18** (NoxStudio `b54e961`, NoxUI `cd7e829`): the window rebuilt as concept D -- the song's graph (On Play, Note Clip per track with its notes drawn small, the instrument node with up to four dials and a light, the Mixer node with a dB slider, M and S per track, Output; wheel zoom, pan, move, fold, Fit), the clicked node's panel docked under it (Piano Roll, read only; the instrument's dials big with the pin they set, a greyed wired Velocity dial, an instrument drop-down, reset), Instruments (the built-in list; click: the selected track plays with it), Mixer / Export for Nox Engine as two tabs of one card (concept D stacks them; one 1080p screen has not the height), dragable borders, opens maximized. Dials: `StudioInstruments` (node type, pin, range from the node registry) set the built-in graphs' input pins; the session renders the track with them (default dials equal the built-in instrument, tested). Tested: NoxStudioTests (dials, master), headless renders at 1920 x 1080 next to the concept. Not tested: Windows, GPU, audio device. Next (step 2): editing notes in the piano roll, Step Sequencer and Drum Kit nodes, dB faders in NoxAudio's Mixer node; step 3: presets and the flute drawing; then the engine exports, a song file, undo |

## Sources of truth

- STK (The Synthesis ToolKit, Perry Cook / Gary Scavone, MIT-style licence): `Flute.cpp`, `JetTable`, `DelayL`, `OnePole`, `PoleZero`.
- TinyMidiLoader `tml.h` (zlib licence) and TinySoundFont `tsf.h` (MIT), commit a3621a19c6504885cd9583e6e26c35bc954fc8ec.
- General MIDI program and drum key numbers (MIDI Manufacturers Association GM 1 tables).

## Fixes found while building S1

- STK's flute plays about 25 cents sharp (its delay line ignores the filters' phase delay). Fixed in the node by the filters' phase
  delay plus a measured curve (24 + 12000 x (f / rate)^2 cents); 96 kHz low notes needed the DC blocker's pole scaled to the rate.
  Result: within 3.5 cents from C4 to C#7 at 44.1 / 48 / 96 kHz.
