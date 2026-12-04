# Core Library
add_library(SoundcoreCore STATIC
    core/audio/AudioEngine.cpp
    core/audio/RingBuffer.cpp
    core/audio/SampleRateConverter.cpp
    core/settings/SettingsManager.cpp
)

target_link_libraries(SoundcoreCore PUBLIC
    Qt6::Core
    Qt6::Multimedia
    Qt6::Concurrent
    ${PORTAUDIO_LIBRARIES}
    ${SOXR_LIBRARIES}
    ${SQLITE3_LIBRARIES}
)

target_include_directories(SoundcoreCore PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/core
    ${PORTAUDIO_INCLUDE_DIRS}
    ${SOXR_INCLUDE_DIRS}
    ${SQLITE3_INCLUDE_DIRS}
)

# DJ Library (Mixxx Integration)
add_library(SoundcoreDJ STATIC
    dj/MixxxIntegration.cpp
)

target_link_libraries(SoundcoreDJ PUBLIC
    Qt6::Core
    Qt6::Widgets
    Qt6::Network
    SoundcoreCore
)

target_include_directories(SoundcoreDJ PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/dj
)

# Recording Library (Audacity Integration)
add_library(SoundcoreRecording STATIC
    recording/AudacityIntegration.cpp
)

target_link_libraries(SoundcoreRecording PUBLIC
    Qt6::Core
    Qt6::Widgets
    Qt6::Qml
    Qt6::Quick
    Qt6::Sql
    SoundcoreCore
    ${FFMPEG_LIBRARIES}
    ${SQLITE3_LIBRARIES}
)

target_include_directories(SoundcoreRecording PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/recording
)

# Hardware Library
add_library(SoundcoreHardware STATIC
    hardware/mixcast4/Mixcast4HID.cpp
    hardware/mixcast4/Mixcast4Manager.cpp
    hardware/mixcast4/Mixcast4Protocol.cpp
    hardware/usb_audio/UsbAudioDevice.cpp
)

target_link_libraries(SoundcoreHardware PUBLIC
    Qt6::Core
    SoundcoreCore
    ${LIBUSB_LIBRARIES}
    ${HIDAPI_LIBRARIES}
)

target_include_directories(SoundcoreHardware PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/hardware
    ${LIBUSB_INCLUDE_DIRS}
    ${HIDAPI_INCLUDE_DIRS}
)

# Streaming Library
add_library(SoundcoreStreaming STATIC
    streaming/spotify/SpotifyManager.cpp
    streaming/tidal/TidalManager.cpp
)

target_link_libraries(SoundcoreStreaming PUBLIC
    Qt6::Core
    Qt6::Network
    SoundcoreCore
)

target_include_directories(SoundcoreStreaming PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/streaming
)

# UI Library
add_library(SoundcoreUI STATIC
    ui/MainWindow.cpp
    ui/DjModeWidget.cpp
    ui/RecordModeWidget.cpp
    ui/WaveformWidget.cpp
    ui/DeckWidget.cpp
    ui/LibraryBrowser.cpp
    ui/TrackHeaderWidget.cpp
    ui/EffectsPanel.cpp
    ui/EffectsRackWidget.cpp
)

target_link_libraries(SoundcoreUI PUBLIC
    Qt6::Core
    Qt6::Widgets
    Qt6::Qml
    Qt6::Quick
    Qt6::Network
    SoundcoreCore
    SoundcoreDJ
    SoundcoreRecording
    SoundcoreHardware
    SoundcoreStreaming
)

target_include_directories(SoundcoreUI PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/ui
)

# QML Resources
qt6_add_resources(SoundcoreUI "resources/qml/qml.qrc")
qt6_add_resources(SoundcoreUI "resources/icons/icons.qrc")