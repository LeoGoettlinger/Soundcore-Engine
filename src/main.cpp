#include <QApplication>
#include <QIcon>
#include <QDir>
#include <QStandardPaths>
#include <QLoggingCategory>

#include "core/audio/AudioEngine.h"
#include "core/settings/SettingsManager.h"
#include "ui/MainWindow.h"
#include "hardware/mixcast4/Mixcast4Manager.h"
#include "streaming/spotify/SpotifyManager.h"
#include "streaming/tidal/TidalManager.h"

int main(int argc, char *argv[])
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#endif
    QApplication::setOrganizationName("SoundcoreEngine");
    QApplication::setApplicationName("Soundcore Engine");
    QApplication::setApplicationVersion("1.0.3");

    QApplication app(argc, argv);
    app.setWindowIcon(QIcon(":/icons/app-icon.png"));

    // Initialize settings first
    SettingsManager::instance().load();

    // Initialize shared audio engine
    AudioEngine& audioEngine = AudioEngine::instance();
    if (!audioEngine.initialize()) {
        qWarning() << "Failed to initialize audio engine - continuing without audio backend";
    }

    // Initialize Mixcast 4 hardware manager
    Mixcast4Manager& mixcastManager = Mixcast4Manager::instance();
    mixcastManager.initialize();

    // Initialize streaming managers
    SpotifyManager::instance().initialize();
    TidalManager::instance().initialize();

    // Create main window
    MainWindow mainWindow;
    mainWindow.show();

    // Connect cleanup
    QObject::connect(&app, &QApplication::aboutToQuit, [&]() {
        SpotifyManager::instance().shutdown();
        TidalManager::instance().shutdown();
        mixcastManager.shutdown();
        audioEngine.shutdown();
        SettingsManager::instance().save();
    });

    return app.exec();
}