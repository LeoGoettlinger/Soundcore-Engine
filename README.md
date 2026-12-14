# Soundcore Engine

**Professional DJ + Recording Hybrid Application**

A unified Linux desktop application combining a **4-deck DJ mixing engine** and **multi-track recording/editing workstation** with **TASCAM Mixcast 4** USB HID hardware integration and **Spotify / Tidal** streaming support.

## Features

### DJ Mode
- 4-deck mixing with FFmpeg multi-format decoding, waveform rendering, BPM estimation, linked tempo/pitch control, and tempo-only sync (no beat alignment)
- Select a deck with its numbered button, play control, or waveform seek; the overview and toolbar transport follow that deck. Loading a track also selects its deck.
- Per-deck 3-band EQ (Low / Mid / High), filter, gain, 8 hotcues, loops, and fixed crossfader assignment (decks 1/3 left, 2/4 right)
- 4 per-deck FX slots with bypass toggles, effect selection, and parameter sliders (`Mix`, `Depth`, `Rate`, `Feedback`); the Master tab provides quick controls, not a master FX bus
- Master mix recording to WAV/FLAC/MP3/OGG/M4A/AIFF
- Local music library scanner and crate/browser integration

### Recording Mode
- Multi-track recording and playback through PortAudio
- In-memory multi-track editing (cut, copy, paste, undo/redo); select a track and Shift-drag on its waveform to select a range. Edits modify samples and use snapshot-based undo; stop or pause recording before editing. Mixer/routing settings are not separate undo steps. Effect parameters outside safe numeric ranges are rejected without changing audio or undo history.
- Per-track FX rack with dynamic per-effect parameter controls (`Amplify`, `Normalize`, `Fade In`, `Fade Out`, `Low Pass Filter`, `High Pass Filter`, `Compressor`, `Reverb`, `Delay`, `Noise Reduction`)
- Multi-format import & export via FFmpeg (`WAV`, `FLAC`, `MP3`, `OGG`, `M4A`, `AIFF`)
- SQLite-backed Soundcore project save/load (`.sceproj`); older Soundcore-generated `.aup3` files can still be opened. Native Audacity `.aup3` projects are **not** supported.

### Mixcast 4 Hardware Integration
- USB HID polling and command control via `hidapi` / `libusb`
- Channel Mic Gain/Mute, 3-band EQ, Pan, HPF/Compressor/Gate protocol support
- Master Gain/Mute, Monitor Level/Mute/Mono/Dim, and Soundpads 1–4 triggers
- JSON preset save/load and Linux udev rules (`packaging/linux/60-soundcore-mixcast4.rules`)

### Streaming Integration
- **Spotify**: OAuth2 PKCE, catalog search, and previews when the service supplies a preview URL; Spotify Connect playback uses an external Connect device rather than a DJ deck
- **Tidal**: OAuth2 PKCE, catalog search and experimental stream lookup/download; API access, formats and playback require verification with a real account
- Unified `StreamingBrowser` available across DJ and Recording workflows

### Technical
- **Qt 6 Widgets** native desktop UI with dark QSS theme (`resources/themes/dark.qss`)
- **Audio Engine** using PortAudio duplex/output fallback, a `RingBuffer` utility, `libsoxr` resampling, and `FFmpeg` codecs. Recording and DJ mix encoding currently allocate and perform I/O in audio callbacks, so real-time safety and low-latency performance are not guaranteed.
- Switching away from recording mode pauses playback or capture and preserves the playhead and captured samples. Switching away from DJ mode pauses decks and finalizes an active mix recording.
- Master meters clear when audio stops or the DJ mode changes; input-only capture reports no output level.
- Waveform displays normalize their peaks without changing stored audio; peak requests are limited to one million display bins.
- The final device-output stage silences non-finite samples before updating its meters and output buffer. This is a safety fallback, not a substitute for real-time-safe processing or healthy input signals.
- Recording track monitoring: **On** routes live input to the master even with transport stopped and alongside playback; **Auto** monitors armed inputs during transport only where no clip is playing. Use headphones or otherwise prevent acoustic feedback before enabling live monitoring.
- Mono device output is the average of the processed left and right channels in both DJ and recording modes; out-of-phase stereo content can cancel. DJ mix recordings remain stereo.
- `RingBuffer` is a single-producer/single-consumer utility: reading, peeking and RMS inspection must share one consumer; clearing or destroying it requires both sides to stop. Full buffers accept only available frames rather than overwriting unread audio.
- Device-facing audio clients can receive input or mix output via their own ring buffers. Arbitrary client-to-client routing is not implemented; capture-buffer overflow reports an xrun and can drop incoming frames. Repeated device and capture-buffer xruns are coalesced while a UI notification is pending.
- **Settings Persistence** via INI configuration (`~/.config/SoundcoreEngine/settings.ini`)
- **GPLv3** open-source license

## Requirements

### Build Dependencies
- CMake 3.22+
- C++20 compiler (GCC 11+, Clang 13+)
- Qt 6.4+ (`Core`, `Widgets`, `Network`, `Multimedia`, `Sql`, `Concurrent`, optional `Test`)
- PortAudio (`portaudio-2.0`)
- `libusb-1.0`
- `hidapi` (`hidapi-hidraw` or `hidapi-libusb`)
- FFmpeg (`libavformat`, `libavcodec`, `libavutil`, `libswresample`)
- SQLite3 (`sqlite3`)
- `libsoxr` (`soxr`)
- JACK (`jack`, optional)
- Vamp SDK (`vamp-sdk`, optional)

### Runtime
- TASCAM Mixcast 4 hardware (optional — works standalone with standard audio devices)
- Spotify / Tidal Developer credentials (optional, configured in **Settings → Streaming**)

## Building

### Quick Build
```bash
./build.sh
```

### Manual Build & Unit Tests
```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel "$(nproc)"
ctest --test-dir build --output-on-failure
./build/SoundcoreEngine
```

### Packaging (.deb & Flatpak)
```bash
# Debian package (.deb) via CPack
cmake --build build --target package
# or: cd build && cpack -G DEB

# Flatpak bundle
flatpak-builder --force-clean build-flatpak packaging/flatpak/io.github.leogoettlinger.SoundcoreEngine.yml
```

Pre-built `.deb` and `.flatpak` packages are also published on [GitHub Releases](https://github.com/LeoGoettlinger/Soundcore-Engine/releases).

### Docker Build
```bash
docker build -t soundcore-engine .
docker run --rm -it \
    --device /dev/snd \
    --device /dev/bus/usb \
    -v /tmp/.X11-unix:/tmp/.X11-unix \
    -e DISPLAY=$DISPLAY \
    soundcore-engine
```

## Project Structure

```
Soundcore-Engine/
├── CMakeLists.txt              # Root CMake, CPack (.deb), and SoundcoreTests config
├── build.sh                    # Convenience build script
├── Dockerfile                  # Ubuntu 24.04 container build
├── packaging/
│   ├── flatpak/                # Flatpak manifest (KDE 6.7 SDK)
│   └── linux/                  # .desktop, AppStream metainfo, Mixcast 4 udev rules
├── src/
│   ├── core/                   # AudioEngine, AudioDecoder/Encoder, RingBuffer, SettingsManager
│   ├── dj/                     # MixxxIntegration (4-deck DSP, FX, hotcues, loops, library)
│   ├── recording/              # Recording engine (tracks, edits, FX, Soundcore SQLite projects)
│   ├── hardware/
│   │   ├── mixcast4/           # Mixcast 4 USB HID driver, protocol codec, presets
│   │   └── usb_audio/          # USB audio device & libsoxr sample rate helpers
│   ├── streaming/
│   │   ├── spotify/            # Spotify OAuth2 & Web API integration
│   │   └── tidal/              # Tidal OAuth2 & API integration
│   └── ui/                     # Qt 6 Widgets UI (MainWindow, DJ/Record modes, Mixcast, Settings)
├── resources/
│   ├── icons/                  # Application & UI SVG/PNG icons
│   └── themes/                 # Dark QSS theme
├── tests/
│   └── test_engines.cpp        # Qt6::Test unit suite (SoundcoreTests)
└── third_party/                # Upstream Mixxx / Audacity reference sources
```

## Configuration

Settings are stored in:
- Linux: `~/.config/SoundcoreEngine/settings.ini`

Configurable sections in **Settings**:
- **Audio**: Sample rate, buffer size, input/output devices
- **Mixcast 4**: Auto-connect, USB polling, preset storage
- **Streaming**: Spotify & Tidal Client ID / Secret and audio quality
- **Paths & UI**: Default library / recording directories and theme (`dark`)

## Limitations and Mixcast 4 mapping

- Live broadcasting, separate headphone cue output and DJ controller mappings are not implemented. The Live Stream button is disabled; the application does not report a broadcast as active.
- DJ decks reject decoded samples outside −16 to +16 (24 dB above normalized full scale) to protect analysis and DSP. Recording projects may still retain larger finite samples.
- DJ effects are simplified: Reverb uses the delay algorithm and Phaser uses the flanger algorithm. Delay tails are cleared when loading a track, re-enabling the effect, or changing the output sample rate. Each active Delay/Reverb slot reserves about 3 MB for the supported sample-rate range.
- Clip splitting and joining are not implemented. Existing cut/paste and effects modify track samples and are undoable, not non-destructive clip edits.
- Native Audacity project files cannot be opened or saved. Older Soundcore files that used the `.aup3` extension are supported only when they match Soundcore's own schema.
- Audio export cannot overwrite the current project file, including through a symbolic or hard link. DJ mix recording also refuses the current recording project and any track loaded in a deck (including links). Mixcast track setup preserves an unnamed project with unsaved edits, even if its tracks contain no audio. One-shot audio exports stage and finalize before replacing an existing destination; they require temporary disk space. Live DJ recordings write directly to their selected output file.
- Project and device sample rates must match during recording/playback; mismatches stop transport with an error. Export resampling is supported. If duplex opening fails, the engine may run output-only and reports that input is unavailable; the configured input is retained for a later retry.
- Audio settings are saved preferences, not a guarantee that the stream accepted them. The Audio Settings tab shows the running configuration and warns when a device or setting could not be applied; missing saved devices are retained rather than silently replaced. Device enumeration occurs at engine initialization; a newly connected device may require an application restart before it appears.
- UI transport requires an active audio stream (and the relevant input/output). Stopping or restarting the stream pauses recording/playback and finalizes DJ mix recording; resume manually after the device is ready. The control thread polls PortAudio stream activity and handles reported unexpected stops; this cannot detect every hardware failure or a stalled stream that still reports active. The audio test tone also requires an active output, and pending tones are cleared when a stream stops.
- Closing while a DJ mix is recording asks for confirmation. The mix is finalized only after other exit prompts are accepted; if finalization fails, the application stays open and reports that the file may be incomplete.
- Mixcast HID commands and the channel labels below require verification on real hardware. They are default logical input assignments, not a guarantee of the audio device's physical channel order. DJ decks play loaded audio; they are not mapped to these live inputs.

| Track | Default input label |
|-------|---------------------|
| 1–4 | Mic 1–4 |
| 5–6 | USB In 1–2 |
| 7 | Bluetooth |
| 8–11 | Soundpad 1–4 |
| 12 | Line In |
| 13–14 | Mix-Minus L/R |

## License

GPLv3 - See [LICENSE](LICENSE) for details.

Third-party licenses:
- Mixxx: GPLv2
- Audacity: GPLv2/GPLv3
- Qt: LGPLv3 / Commercial
- PortAudio: MIT
- FFmpeg: LGPL/GPL

## Contributing

1. Fork the repository
2. Create a feature branch
3. Make your changes
4. Run unit tests: `ctest --test-dir build --output-on-failure`
5. Submit a Pull Request

## Support

- Repository & Issues: https://github.com/LeoGoettlinger/Soundcore-Engine/issues
- Releases: https://github.com/LeoGoettlinger/Soundcore-Engine/releases

## Acknowledgments

- **Mixxx Team** - Open-source DJ software reference
- **Audacity Team** - Open-source audio editor reference
- **Sean Heiney** - HID protocol reverse-engineering inspiration
- **TASCAM** - Mixcast 4 hardware
- **Qt Project** - Qt 6 framework
