cmake_minimum_required(VERSION 3.22)
project(SoundcoreEngine VERSION 1.0.4 LANGUAGES CXX)

# C++20 required (Mixxx 2.5+ requirement)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Qt6 configuration
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS
    Core
    Widgets
    Network
    Multimedia
    Sql
    Concurrent
)
find_package(Qt6 6.4 QUIET COMPONENTS Test)

# Package dependencies
find_package(PkgConfig REQUIRED)

# PortAudio - cross-platform audio I/O
pkg_check_modules(PORTAUDIO REQUIRED IMPORTED_TARGET portaudio-2.0)

# libusb/hidapi - Mixcast HID control
pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)
pkg_check_modules(HIDAPI IMPORTED_TARGET hidapi-hidraw)
if(NOT HIDAPI_FOUND)
    pkg_check_modules(HIDAPI REQUIRED IMPORTED_TARGET hidapi-libusb)
endif()

# FFmpeg - audio encoding/decoding
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswresample)

# SQLite3 - Audacity AUP3 project format
pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)

# Samplerate - libsoxr for sample rate conversion
pkg_check_modules(SOXR REQUIRED IMPORTED_TARGET soxr)

# Optional: JACK for low-latency audio
pkg_check_modules(JACK IMPORTED_TARGET jack)

# Optional: Vamp for audio analysis plugins
pkg_check_modules(VAMP IMPORTED_TARGET vamp-sdk)

# Subdirectories - only build our code, third_party are reference only
add_subdirectory(src)

# Main executable
add_executable(SoundcoreEngine
    src/main.cpp
    resources/icons/icons.qrc
    resources/themes/themes.qrc
)

target_include_directories(SoundcoreEngine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(SoundcoreEngine PRIVATE
    Qt6::Core
    Qt6::Widgets
    Qt6::Network
    Qt6::Multimedia
    Qt6::Sql
    Qt6::Concurrent
    PkgConfig::PORTAUDIO
    PkgConfig::LIBUSB
    PkgConfig::HIDAPI
    PkgConfig::FFMPEG
    PkgConfig::SQLITE3
    PkgConfig::SOXR
    SoundcoreCore
    SoundcoreDJ
    SoundcoreRecording
    SoundcoreHardware
    SoundcoreStreaming
    SoundcoreUI
)

if(JACK_FOUND)
    target_link_libraries(SoundcoreEngine PRIVATE PkgConfig::JACK)
endif()

if(Qt6Test_FOUND)
    enable_testing()
    add_executable(SoundcoreTests tests/test_engines.cpp)
    target_include_directories(SoundcoreTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(SoundcoreTests PRIVATE
        Qt6::Test
        Qt6::Core
        Qt6::Widgets
        Qt6::Network
        Qt6::Sql
        SoundcoreCore
        SoundcoreDJ
        SoundcoreRecording
        SoundcoreHardware
        SoundcoreStreaming
        SoundcoreUI
    )
    add_test(NAME SoundcoreTests COMMAND SoundcoreTests)
    set_tests_properties(SoundcoreTests PROPERTIES TIMEOUT 180)
endif()

# Install
install(TARGETS SoundcoreEngine
    RUNTIME DESTINATION bin
    BUNDLE DESTINATION .
)

if(UNIX AND NOT APPLE)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/io.github.leogoettlinger.SoundcoreEngine.desktop"
        DESTINATION share/applications
    )
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/io.github.leogoettlinger.SoundcoreEngine.metainfo.xml"
        DESTINATION share/metainfo
    )
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/app-icon.svg"
        DESTINATION share/icons/hicolor/scalable/apps
        RENAME io.github.leogoettlinger.SoundcoreEngine.svg
    )
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/app-icon.png"
        DESTINATION share/icons/hicolor/256x256/apps
        RENAME io.github.leogoettlinger.SoundcoreEngine.png
    )
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/60-soundcore-mixcast4.rules"
        DESTINATION lib/udev/rules.d
    )
endif()

# CPack for packaging (.deb, .tar.gz, etc.)
include(InstallRequiredSystemLibraries)
set(CPACK_PACKAGE_NAME "soundcore-engine")
set(CPACK_PACKAGE_VENDOR "Soundcore Engine Contributors")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Professional DJ + Recording Hybrid Application")
set(CPACK_PACKAGE_DESCRIPTION "Soundcore Engine combines DJ performance and multi-track recording with TASCAM Mixcast 4 hardware integration and Spotify/Tidal streaming.")
set(CPACK_PACKAGE_CONTACT "LeoGoettlinger <https://github.com/LeoGoettlinger/Soundcore-Engine>")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/LeoGoettlinger/Soundcore-Engine")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_VERSION_MAJOR "${PROJECT_VERSION_MAJOR}")
set(CPACK_PACKAGE_VERSION_MINOR "${PROJECT_VERSION_MINOR}")
set(CPACK_PACKAGE_VERSION_PATCH "${PROJECT_VERSION_PATCH}")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_DEBIAN_PACKAGE_SECTION "sound")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "libqt6sql6-sqlite")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
include(CPack)
