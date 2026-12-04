cmake_minimum_required(VERSION 3.22)
project(SoundcoreEngine VERSION 1.0.0 LANGUAGES CXX)

# C++20 required (Mixxx 2.5+ requirement)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Qt6 configuration
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS
    Core
    Widgets
    Qml
    Quick
    Network
    Multimedia
    Sql
    Concurrent
)

# Package dependencies
find_package(PkgConfig REQUIRED)

# PortAudio - cross-platform audio I/O
pkg_check_modules(PORTAUDIO REQUIRED portaudio-2.0)

# libusb/hidapi - Mixcast HID control
pkg_check_modules(LIBUSB REQUIRED libusb-1.0)
pkg_check_modules(HIDAPI REQUIRED hidapi-hidraw)

# FFmpeg - audio encoding/decoding
pkg_check_modules(FFMPEG REQUIRED libavformat libavcodec libavutil libswresample)

# SQLite3 - Audacity AUP3 project format
pkg_check_modules(SQLITE3 REQUIRED sqlite3)

# Samplerate - libsoxr for sample rate conversion
pkg_check_modules(SOXR REQUIRED soxr)

# Optional: JACK for low-latency audio
pkg_check_modules(JACK jack)

# Optional: Vamp for audio analysis plugins
pkg_check_modules(VAMP vamp-sdk)

# Include directories
include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${PORTAUDIO_INCLUDE_DIRS}
    ${LIBUSB_INCLUDE_DIRS}
    ${HIDAPI_INCLUDE_DIRS}
    ${FFMPEG_INCLUDE_DIRS}
    ${SQLITE3_INCLUDE_DIRS}
    ${SOXR_INCLUDE_DIRS}
)

if(JACK_FOUND)
    include_directories(${JACK_INCLUDE_DIRS})
endif()

# Subdirectories - only build our code, third_party are reference only
# add_subdirectory(third_party/mixxx)        # Mixxx as library (disabled - version conflicts)
# add_subdirectory(third_party/audacity)     # Audacity core as library (disabled - version conflicts)
add_subdirectory(src)

# Main executable
add_executable(SoundcoreEngine
    src/main.cpp
)

target_link_libraries(SoundcoreEngine PRIVATE
    Qt6::Core
    Qt6::Widgets
    Qt6::Qml
    Qt6::Quick
    Qt6::Network
    Qt6::Multimedia
    Qt6::Sql
    Qt6::Concurrent
    ${PORTAUDIO_LIBRARIES}
    ${LIBUSB_LIBRARIES}
    ${HIDAPI_LIBRARIES}
    ${FFMPEG_LIBRARIES}
    ${SQLITE3_LIBRARIES}
    ${SOXR_LIBRARIES}
    SoundcoreCore
    SoundcoreDJ
    SoundcoreRecording
    SoundcoreHardware
    SoundcoreStreaming
    SoundcoreUI
)

if(JACK_FOUND)
    target_link_libraries(SoundcoreEngine PRIVATE ${JACK_LIBRARIES})
endif()

# Install
install(TARGETS SoundcoreEngine
    RUNTIME DESTINATION bin
    BUNDLE DESTINATION .
)

# CPack for packaging
include(InstallRequiredSystemLibraries)
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_VERSION_MAJOR "${PROJECT_VERSION_MAJOR}")
set(CPACK_PACKAGE_VERSION_MINOR "${PROJECT_VERSION_MINOR}")
set(CPACK_PACKAGE_VERSION_PATCH "${PROJECT_VERSION_PATCH}")
include(CPack)