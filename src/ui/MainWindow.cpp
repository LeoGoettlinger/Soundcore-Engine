#include "MainWindow.h"
#include "DjModeWidget.h"
#include "RecordModeWidget.h"
#include "MixxxIntegration.h"
#include "AudacityIntegration.h"
#include "core/audio/AudioEngine.h"
#include "core/settings/SettingsManager.h"
#include "hardware/mixcast4/Mixcast4Manager.h"
#include "streaming/spotify/SpotifyManager.h"
#include "streaming/tidal/TidalManager.h"
#include <QStackedWidget>
#include <QComboBox>
#include <QToolBar>
#include <QMenuBar>
#include <QStatusBar>
#include <QLabel>
#include <QVBoxLayout>
#include <QSettings>
#include <QMessageBox>
#include <QCloseEvent>
#include <QTimer>
#include <QDebug>

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
{
    setupUi();
    loadSettings();

    // Initialize core components
    m_audioEngine = &AudioEngine::instance();
    m_mixxxIntegration = new MixxxIntegration(this);
    m_audacityIntegration = new AudacityIntegration(this);
    m_mixcastManager = &Mixcast4Manager::instance();

    // Initialize integrations
    m_mixxxIntegration->initialize();
    m_audacityIntegration->initialize();
    m_mixcastManager->initialize();

    // Initialize streaming
    SpotifyManager::instance().initialize();
    TidalManager::instance().initialize();

    // Create mode widgets
    m_djWidget = new DjModeWidget(m_mixxxIntegration);
    m_djWidget->setAudioEngine(m_audioEngine);

    m_recordWidget = new RecordModeWidget(m_audacityIntegration);
    m_recordWidget->setAudioEngine(m_audioEngine);

    m_stackedWidget->addWidget(m_djWidget);       // Index 0 = DJ
    m_stackedWidget->addWidget(m_recordWidget);   // Index 1 = Recording

    // Connect signals
    connect(m_modeComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onModeChanged);

    connect(m_audioEngine, &AudioEngine::modeChanged,
            this, [this](AudioEngine::Mode mode) {
                int index = (mode == AudioEngine::Mode::DJ) ? 0 : 1;
                if (m_modeComboBox->currentIndex() != index) {
                    m_modeComboBox->blockSignals(true);
                    m_modeComboBox->setCurrentIndex(index);
                    m_modeComboBox->blockSignals(false);
                }
                m_stackedWidget->setCurrentIndex(index);
            });

    connect(m_mixcastManager, &Mixcast4Manager::deviceConnected,
            this, &MainWindow::onMixcastConnected);
    connect(m_mixcastManager, &Mixcast4Manager::deviceDisconnected,
            this, &MainWindow::onMixcastDisconnected);
    connect(m_mixcastManager, &Mixcast4Manager::errorOccurred,
            this, &MainWindow::onErrorOccurred);

    connect(&SettingsManager::instance(), &SettingsManager::audioSettingsChanged,
            this, &MainWindow::onAudioSettingsChanged);

    // Apply initial audio settings
    onAudioSettingsChanged();

    // Start audio engine
    m_audioEngine->initialize();

    // Update status bar periodically
    QTimer* statusTimer = new QTimer(this);
    connect(statusTimer, &QTimer::timeout, this, [this]() {
        if (m_audioEngine) {
            double latency = m_audioEngine->getRoundTripLatency() * 1000;
            m_latencyLabel->setText(QString("Latency: %1 ms").arg(latency, 0, 'f', 1));
            m_sampleRateLabel->setText(QString("Sample Rate: %1 Hz").arg(m_audioEngine->sampleRate()));
        }
    });
    statusTimer->start(1000);

    // Set initial mode
    SettingsManager& settings = SettingsManager::instance();
    if (settings.startInDjMode()) {
        m_modeComboBox->setCurrentIndex(0);
    } else {
        m_modeComboBox->setCurrentIndex(1);
    }

    qInfo() << "MainWindow initialized";
}

MainWindow::~MainWindow()
{
    saveSettings();

    // Cleanup
    m_audioEngine->shutdown();
    m_mixcastManager->shutdown();

    if (m_mixxxIntegration) {
        m_mixxxIntegration->shutdown();
        delete m_mixxxIntegration;
    }
    if (m_audacityIntegration) {
        m_audacityIntegration->shutdown();
        delete m_audacityIntegration;
    }

    SpotifyManager::instance().shutdown();
    TidalManager::instance().shutdown();
}

void MainWindow::setupUi()
{
    setWindowTitle(tr("Soundcore Engine"));
    setMinimumSize(1280, 800);
    resize(1600, 1000);

    // Central stacked widget
    m_stackedWidget = new QStackedWidget(this);
    setCentralWidget(m_stackedWidget);

    setupMenuBar();
    setupToolBar();
    setupStatusBar();
}

void MainWindow::setupMenuBar()
{
    // File menu
    auto* fileMenu = menuBar()->addMenu(tr("&File"));
    fileMenu->addAction(tr("&New Project"), this, [](){});
    fileMenu->addAction(tr("&Open Project..."), this, [](){});
    fileMenu->addSeparator();
    fileMenu->addAction(tr("&Save"), this, [](){});
    fileMenu->addAction(tr("Save &As..."), this, [](){});
    fileMenu->addSeparator();
    fileMenu->addAction(tr("Import Audio..."), this, [](){});
    fileMenu->addAction(tr("Export Audio..."), this, [](){});
    fileMenu->addSeparator();
    fileMenu->addAction(tr("E&xit"), this, &QMainWindow::close);

    // Mode menu
    auto* modeMenu = menuBar()->addMenu(tr("&Mode"));
    modeMenu->addAction(tr("&DJ Mode"), this, [this]() { m_modeComboBox->setCurrentIndex(0); });
    modeMenu->addAction(tr("&Recording Mode"), this, [this]() { m_modeComboBox->setCurrentIndex(1); });

    // Audio menu
    auto* audioMenu = menuBar()->addMenu(tr("&Audio"));
    m_audioSettingsAction = audioMenu->addAction(tr("Audio &Settings..."), this, [](){
        // TODO: Show audio settings dialog
    });
    m_mixcastSettingsAction = audioMenu->addAction(tr("&Mixcast 4 Settings..."), this, [](){
        // TODO: Show Mixcast settings dialog
    });
    audioMenu->addSeparator();
    audioMenu->addAction(tr("&MIDI Settings..."), this, [](){});

    // Streaming menu
    auto* streamingMenu = menuBar()->addMenu(tr("&Streaming"));
    streamingMenu->addAction(tr("&Spotify Login"), this, [](){
        SpotifyManager::instance().auth()->authenticate();
    });
    streamingMenu->addAction(tr("&Tidal Login"), this, [](){
        TidalManager::instance().authenticate();
    });
    streamingMenu->addSeparator();
    streamingMenu->addAction(tr("Streaming &Settings..."), this, [](){});

    // View menu
    auto* viewMenu = menuBar()->addMenu(tr("&View"));
    viewMenu->addAction(tr("&Full Screen"), this, [this]() {
        setWindowState(windowState() ^ Qt::WindowFullScreen);
    });

    // Help menu
    auto* helpMenu = menuBar()->addMenu(tr("&Help"));
    helpMenu->addAction(tr("&Documentation"), this, [](){
        QDesktopServices::openUrl(QUrl("https://github.com/soundcore-engine/docs"));
    });
    helpMenu->addAction(tr("&Report Issue"), this, [](){
        QDesktopServices::openUrl(QUrl("https://github.com/soundcore-engine/issues"));
    });
    helpMenu->addSeparator();
    helpMenu->addAction(tr("&About"), this, [](){
        QMessageBox::about(nullptr, tr("About Soundcore Engine"),
            tr("Soundcore Engine v1.0\n"
               "DJ + Recording Hybrid Application\n"
               "Built on Mixxx, Audacity, and Qt6\n"
               "\n"
               "© 2024 Soundcore Engine Contributors"));
    });
}

void MainWindow::setupToolBar()
{
    auto* toolBar = addToolBar(tr("Main Toolbar"));
    toolBar->setMovable(false);
    toolBar->setIconSize(QSize(24, 24));

    // Mode switcher (top-left as requested)
    m_modeComboBox = new QComboBox();
    m_modeComboBox->addItem(tr("🎧 DJ Mode"));
    m_modeComboBox->addItem(tr("🎙 Recording Mode"));
    m_modeComboBox->setMinimumWidth(180);
    m_modeComboBox->setMaximumWidth(220);
    m_modeComboBox->setToolTip(tr("Switch between DJ and Recording modes"));

    toolBar->addWidget(m_modeComboBox);
    toolBar->addSeparator();

    // Transport controls (visible in both modes)
    toolBar->addAction(style()->standardIcon(QStyle::SP_MediaPlay), tr("Play"), this, [](){});
    toolBar->addAction(style()->standardIcon(QStyle::SP_MediaPause), tr("Pause"), this, [](){});
    toolBar->addAction(style()->standardIcon(QStyle::SP_MediaStop), tr("Stop"), this, [](){});
    toolBar->addSeparator();

    toolBar->addAction(style()->standardIcon(QStyle::SP_DialogSaveButton), tr("Record"), this, [](){});
    toolBar->addSeparator();

    toolBar->addAction(tr("Settings"), this, [](){});
}

void MainWindow::setupStatusBar()
{
    m_statusLabel = new QLabel(tr("Ready"));
    m_statusLabel->setMinimumWidth(200);
    statusBar()->addWidget(m_statusLabel, 1);

    m_latencyLabel = new QLabel("Latency: -- ms");
    m_latencyLabel->setMinimumWidth(120);
    statusBar()->addPermanentWidget(m_latencyLabel);

    m_sampleRateLabel = new QLabel("Sample Rate: -- Hz");
    m_sampleRateLabel->setMinimumWidth(150);
    statusBar()->addPermanentWidget(m_sampleRateLabel);

    // Mixcast status
    QLabel* mixcastLabel = new QLabel("Mixcast: Disconnected");
    mixcastLabel->setMinimumWidth(180);
    mixcastLabel->setObjectName("mixcastStatus");
    statusBar()->addPermanentWidget(mixcastLabel);
}

void MainWindow::loadSettings()
{
    SettingsManager& settings = SettingsManager::instance();
    settings.load();

    // Window geometry
    QSettings appSettings;
    restoreGeometry(appSettings.value("window/geometry").toByteArray());
    restoreState(appSettings.value("window/state").toByteArray());

    // Theme
    QString theme = settings.theme();
    if (theme == "dark") {
        qApp->setStyleSheet("..."); // Would load dark theme
    } else if (theme == "light") {
        qApp->setStyleSheet("..."); // Would load light theme
    }
}

void MainWindow::saveSettings()
{
    SettingsManager& settings = SettingsManager::instance();
    settings.save();

    QSettings appSettings;
    appSettings.setValue("window/geometry", saveGeometry());
    appSettings.setValue("window/state", saveState());
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (m_audioEngine->isRecording() || m_audioEngine->getMode() == AudioEngine::Mode::Recording) {
        // Check if recording in progress
        QMessageBox::StandardButton reply = QMessageBox::question(this, tr("Confirm Exit"),
            tr("Recording may be in progress. Are you sure you want to exit?"),
            QMessageBox::Yes | QMessageBox::No);
        if (reply == QMessageBox::No) {
            event->ignore();
            return;
        }
    }

    saveSettings();
    event->accept();
}

void MainWindow::onModeChanged(int index)
{
    if (index == 0) {
        m_audioEngine->setMode(AudioEngine::Mode::DJ);
        m_currentMode = AppMode::DJ;
        m_statusLabel->setText(tr("DJ Mode"));
    } else {
        m_audioEngine->setMode(AudioEngine::Mode::Recording);
        m_currentMode = AppMode::Recording;
        m_statusLabel->setText(tr("Recording Mode"));

        // Auto-setup Mixcast recording when switching to recording mode
        m_audacityIntegration->setupMixcastRecording();
    }

    m_stackedWidget->setCurrentIndex(index);
}

void MainWindow::onAudioSettingsChanged()
{
    SettingsManager& settings = SettingsManager::instance();

    m_audioEngine->setSampleRate(settings.sampleRate());
    m_audioEngine->setBufferSize(settings.bufferSize());
    m_audioEngine->setInputDevice(settings.inputDeviceId());
    m_audioEngine->setOutputDevice(settings.outputDeviceId());
}

void MainWindow::onMixcastConnected()
{
    m_statusLabel->setText(tr("Mixcast 4 Connected"));
    QLabel* mixcastLabel = statusBar()->findChild<QLabel*>("mixcastStatus");
    if (mixcastLabel) {
        mixcastLabel->setText("Mixcast: Connected");
        mixcastLabel->setStyleSheet("color: #00aa00;");
    }
}

void MainWindow::onMixcastDisconnected()
{
    m_statusLabel->setText(tr("Mixcast 4 Disconnected"));
    QLabel* mixcastLabel = statusBar()->findChild<QLabel*>("mixcastStatus");
    if (mixcastLabel) {
        mixcastLabel->setText("Mixcast: Disconnected");
        mixcastLabel->setStyleSheet("color: #ff4444;");
    }
}

void MainWindow::onErrorOccurred(const QString& message)
{
    m_statusLabel->setText(tr("Error: %1").arg(message));
    qWarning() << "Application error:" << message;
}