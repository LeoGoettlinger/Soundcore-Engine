#include <QApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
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
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    QApplication::setOrganizationName("SoundcoreEngine");
    QApplication::setApplicationName("Soundcore Engine");
    QApplication::setApplicationVersion("1.0.0");

    QApplication app(argc, argv);
    app.setWindowIcon(QIcon(":/icons/app-icon.png"));

    // Initialize settings first
    SettingsManager::instance().load();

    // Initialize shared audio engine
    AudioEngine& audioEngine = AudioEngine::instance();
    if (!audioEngine.initialize()) {
        qCritical() << "Failed to initialize audio engine";
        return -1;
    }

    // Initialize Mixcast 4 hardware manager
    Mixcast4Manager& mixcastManager = Mixcast4Manager::instance();
    mixcastManager.initialize();

    // Initialize streaming managers
    SpotifyManager::instance().initialize();
    TidalManager::instance().initialize();

    // Create main window (QML-based)
    MainWindow mainWindow;
    mainWindow.show();

    // Connect cleanup
    QObject::connect(&app, &QApplication::aboutToQuit, [&]() {
        mixcastManager.shutdown();
        audioEngine.shutdown();
        SettingsManager::instance().save();
    });

    return app.exec();
}