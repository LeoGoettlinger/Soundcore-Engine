# Soundcore Engine

**Professional DJ + Recording Hybrid Application**

A unified application combining the power of **Mixxx** (DJ performance) and **Audacity** (multi-track recording) with full **Mixcast 4** hardware integration and **Spotify/Tidal** streaming support.

## Features

### 🎧 DJ Mode (Mixxx-powered)
- 4-deck mixing with waveforms, BPM/key detection, sync
- Effects chains, hotcues, loops, sampler decks
- Vinyl control (timecode) support
- Controller mappings for 129+ MIDI/HID controllers
- Broadcasting to Icecast/Shoutcast
- Library management with smart crates

### 🎙 Recording Mode (Audacity-powered)
- 14-track simultaneous recording (Mixcast 4 channels)
- Multi-track editing, cutting, pasting, effects
- VST3/LADSPA/LV2 plugin support
- Export to WAV, FLAC, MP3, OGG, M4A
- Punch-in/out, loop recording, overdub
- Project format: AUP3 (SQLite-based)

### 🎚 Mixcast 4 Hardware Integration
- Full USB HID control (faders, mutes, EQ, compressor, routing)
- Soundpad triggering and level control
- Headphone mix management
- Monitor section control (mono, dim, mute)
- Routing matrix (13 sources × 14 destinations)
- Preset save/load

### 🎵 Streaming Integration
- **Spotify**: OAuth2 authentication, search, playback via Web API
- **Tidal**: OAuth2 authentication, search, high-quality audio
- Unified browser in both modes
- Offline caching of metadata

### 🔧 Technical
- **Plugin Architecture**: Shared audio engine, separate mode modules
- **Qt6/QML**: Modern, hardware-accelerated UI
- **PortAudio/JACK**: Low-latency cross-platform audio
- **GPLv3**: Fully open source

## Requirements

### Build Dependencies
- CMake 3.22+
- C++20 compiler (GCC 11+, Clang 13+, MSVC 19.30+)
- Qt 6.5+ (Core, Widgets, QML, Quick, Network, Multimedia, Sql, Concurrent)
- PortAudio 19+
- libusb-1.0
- hidapi
- FFmpeg (libavformat, libavcodec, libavutil, libswresample)
- SQLite3
- libsoxr
- JACK (optional, for low-latency)
- Vamp SDK (optional, for audio analysis)

### Runtime
- Mixcast 4 hardware (optional, works with any USB audio interface)
- Spotify Developer Account (for streaming)
- Tidal Developer Account (for streaming)

## Building

### Quick Build
```bash
./build.sh
```

### Manual Build
```bash
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release -G Ninja
ninja
sudo ninja install
```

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
soundcore-engine/
├── CMakeLists.txt              # Root build config
├── build.sh                    # Build script
├── third_party/                # Git submodules
│   ├── mixxx/                  # Mixxx DJ software
│   ├── audacity/               # Audacity audio editor
│   └── rodey/                  # RODECaster HID protocol reference
├── src/
│   ├── core/                   # Shared audio engine, settings
│   ├── dj/                     # Mixxx integration layer
│   ├── recording/              # Audacity integration layer
│   ├── hardware/
│   │   ├── mixcast4/           # Mixcast 4 HID driver
│   │   └── usb_audio/          # Generic USB audio management
│   ├── streaming/
│   │   ├── spotify/            # Spotify Web API integration
│   │   └── tidal/              # Tidal API integration
│   └── ui/                     # Qt/QML UI components
├── resources/
│   ├── qml/                    # QML UI components
│   ├── icons/                  # SVG icons
│   └── themes/                 # QSS stylesheets
└── tests/                      # Unit tests
```

## Configuration

Settings are stored in:
- Linux: `~/.config/SoundcoreEngine/settings.ini`
- macOS: `~/Library/Preferences/com.soundcore.engine.plist`
- Windows: `%APPDATA%\SoundcoreEngine\settings.ini`

### Audio Settings
- Backend: PortAudio / JACK / PipeWire
- Sample Rate: 44.1kHz - 192kHz
- Buffer Size: 64 - 2048 frames
- Input/Output Device Selection

### Mixcast 4 Settings
- Auto-connect on startup
- Channel routing presets
- Soundpad assignments
- Monitor mix configuration

### Streaming
- Spotify Client ID/Secret
- Tidal Client ID/Secret
- Audio quality preferences

## Mixcast 4 Channel Mapping

| Channel | Source | DJ Mode | Recording Mode |
|---------|--------|---------|----------------|
| 1-4 | Mic 1-4 | Deck 1-4 Input | Track 1-4 |
| 5-6 | USB In 1-2 | Deck 3-4 Input | Track 5-6 |
| 7 | Bluetooth | Aux Input | Track 7 |
| 8-11 | Soundpad 1-4 | Sampler Decks | Track 8-11 |
| 12 | Line In (TRRS) | Deck 4 Input | Track 12 |
| 13-14 | Mix-Minus L/R | Broadcast Out | Track 13-14 |

## Development

### Adding Controller Mappings
Create JavaScript mapping in `resources/controllers/`:
```javascript
// resources/controllers/mixcast4.js
function init() { /* ... */ }
function shutdown() { /* ... */ }
```

### Adding Effects
Effects can be added as:
1. **Native** (C++ in `src/dj/` or `src/recording/`)
2. **LADSPA/LV2** (shared libraries)
3. **VST3** (via Carla bridge in Recording mode)

### Building for Distribution
```bash
# AppImage (Linux)
./build.sh -DBUILD_APPIMAGE=ON

# DMG (macOS)
./build.sh -DBUILD_DMG=ON

# NSIS Installer (Windows)
./build.sh -DBUILD_NSIS=ON
```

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
4. Run tests: `ctest --output-on-failure`
5. Submit a Pull Request

## Support

- Documentation: https://soundcore-engine.github.io/docs
- Issues: https://github.com/soundcore-engine/issues
- Discussions: https://github.com/soundcore-engine/discussions
- Discord: https://discord.gg/soundcore-engine

## Acknowledgments

- **Mixxx Team** - Amazing open-source DJ software
- **Audacity Team** - Legendary audio editor
- **Sean Heiney** - rodey HID protocol reverse engineering
- **TASCAM** - Mixcast 4 hardware
- **Qt Company** - Qt framework
- **All Contributors** - Making this possible