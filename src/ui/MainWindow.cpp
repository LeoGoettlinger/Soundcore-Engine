#include "MainWindow.h"
#include "AudacityIntegration.h"
#include "DjModeWidget.h"
#include "MixcastPanel.h"
#include "MixxxIntegration.h"
#include "RecordModeWidget.h"
#include "SettingsDialog.h"
#include "core/audio/AudioEngine.h"
#include "core/settings/SettingsManager.h"
#include "hardware/mixcast4/Mixcast4Manager.h"
#include "streaming/spotify/SpotifyManager.h"
#include "streaming/tidal/TidalManager.h"
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QFile>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QSettings>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStyle>
#include <QTimer>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>
#include <QDebug>

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
{
    setupUi();
    loadSettings();

    m_audioEngine = &AudioEngine::instance();
    m_mixxxIntegration = new MixxxIntegration(this);
    m_audacityIntegration = new AudacityIntegration(this);
    m_mixcastManager = &Mixcast4Manager::instance();

    m_mixxxIntegration->initialize();
    m_audacityIntegration->initialize();
    // Keep DJ mix output away from the current recording project, including
    // when the project is opened, saved under a new name, or reset.
    connect(m_audacityIntegration, &AudacityIntegration::projectCreated,
            m_mixxxIntegration, &MixxxIntegration::setProtectedProjectPath);
    connect(m_audacityIntegration, &AudacityIntegration::projectOpened,
            m_mixxxIntegration, &MixxxIntegration::setProtectedProjectPath);
    connect(m_audacityIntegration, &AudacityIntegration::projectSaved,
            m_mixxxIntegration, &MixxxIntegration::setProtectedProjectPath);
    m_mixxxIntegration->setProtectedProjectPath(m_audacityIntegration->currentProjectPath());

    m_djWidget = new DjModeWidget(m_mixxxIntegration);
    m_djWidget->setAudioEngine(m_audioEngine);

    m_recordWidget = new RecordModeWidget(m_audacityIntegration);
    m_recordWidget->setAudioEngine(m_audioEngine);

    m_stackedWidget->addWidget(m_djWidget);       // Index 0 = DJ
    m_stackedWidget->addWidget(m_recordWidget);   // Index 1 = Recording

    connect(m_djWidget, &DjModeWidget::openStreamingSettingsRequested, this, [this]() {
        openSettingsDialog(2);
    });
    connect(m_djWidget, &DjModeWidget::statusMessage, this, [this](const QString& msg) {
        if (m_statusLabel) m_statusLabel->setText(msg);
    });
    connect(m_recordWidget, &RecordModeWidget::statusMessage, this, [this](const QString& msg) {
        if (m_statusLabel) m_statusLabel->setText(msg);
    });

    connect(m_modeComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onModeChanged);

    connect(m_audioEngine, &AudioEngine::errorOccurred, this, &MainWindow::onErrorOccurred);
    connect(m_audioEngine, &AudioEngine::xrunOccurred, this, [this]() {
        if (m_statusLabel)
            m_statusLabel->setText(tr("Audio buffer overrun or underrun; audio may have been lost."));
    });
    connect(m_audioEngine, &AudioEngine::modeAboutToChange, this, [this](AudioEngine::Mode next) {
        // Stop the old transport before the audio callback switches modes.
        if (next == AudioEngine::Mode::DJ) {
            if (m_audacityIntegration && m_audacityIntegration->isRecording())
                m_statusLabel->setText(tr("Recording paused because the mode changed."));
            else if (m_audacityIntegration && m_audacityIntegration->isPlaying())
                m_statusLabel->setText(tr("Playback paused because the mode changed."));
            if (m_recordWidget) m_recordWidget->pausePlayback();
        } else if (m_djWidget && m_mixxxIntegration) {
            const bool recording = m_mixxxIntegration->isRecording();
            bool playing = false;
            for (int deck = 1; deck <= 4; ++deck) playing |= m_mixxxIntegration->isPlaying(deck);
            // Report before stopping: finalization failures must remain visible.
            if (playing && recording)
                m_statusLabel->setText(tr("DJ playback paused and mix recording stopped because the mode changed."));
            else if (recording)
                m_statusLabel->setText(tr("DJ mix recording stopped because the mode changed."));
            else if (playing)
                m_statusLabel->setText(tr("DJ playback paused because the mode changed."));
            m_djWidget->pauseAll();
            m_djWidget->stopMixRecording();
        }
    });
    connect(m_audioEngine, &AudioEngine::modeChanged, this, [this](AudioEngine::Mode mode) {
        syncModeUi(mode == AudioEngine::Mode::DJ ? 0 : 1);
    });

    connect(m_mixcastManager, &Mixcast4Manager::deviceConnected,
            this, &MainWindow::onMixcastConnected);
    connect(m_mixcastManager, &Mixcast4Manager::deviceDisconnected,
            this, &MainWindow::onMixcastDisconnected);
    connect(m_mixcastManager, &Mixcast4Manager::errorOccurred,
            this, &MainWindow::onErrorOccurred);

    connect(&SettingsManager::instance(), &SettingsManager::settingsChanged,
            this, &MainWindow::onAudioSettingChanged);

    m_audioEngine->initialize();
    QTimer* statusTimer = new QTimer(this);
    connect(statusTimer, &QTimer::timeout, this, [this]() {
        if (m_audioEngine) {
            double latency = m_audioEngine->getRoundTripLatency() * 1000;
            m_latencyLabel->setText(QString("Latency: %1 ms").arg(latency, 0, 'f', 1));
            m_sampleRateLabel->setText(QString("Sample Rate: %1 Hz").arg(static_cast<int>(m_audioEngine->sampleRate())));
        }
    });
    statusTimer->start(1000);

    SettingsManager& settings = SettingsManager::instance();
    // Explicitly apply startup mode even if the combo already shows that item.
    onModeChanged(settings.startInDjMode() ? 0 : 1);
    // Surface startup audio failures after mode setup.
    applySavedAudioSettings();
    m_audacityIntegration->createProject(static_cast<int>(m_audioEngine->sampleRate()), 2);
    m_audacityIntegration->setupMixcastRecording();

    qInfo() << "MainWindow initialized";
}

MainWindow::~MainWindow()
{
    saveSettings();

    if (m_mixxxIntegration) {
        m_mixxxIntegration->shutdown();
        delete m_mixxxIntegration;
    }
    if (m_audacityIntegration) {
        m_audacityIntegration->shutdown();
        delete m_audacityIntegration;
    }
}

void MainWindow::setupUi()
{
    setWindowTitle(tr("Soundcore Engine"));
    setMinimumSize(1120, 720);
    resize(1480, 920);

    m_stackedWidget = new QStackedWidget(this);
    setCentralWidget(m_stackedWidget);

    setupMenuBar();
    setupToolBar();
    setupStatusBar();
}

void MainWindow::setupMenuBar()
{
    auto* fileMenu = menuBar()->addMenu(tr("&File"));
    fileMenu->addAction(tr("&New Recording Project"), this, [this]() {
        m_modeComboBox->setCurrentIndex(1);
        if (m_recordWidget) m_recordWidget->newProject();
    });
    fileMenu->addAction(tr("&Open Project..."), this, [this]() {
        m_modeComboBox->setCurrentIndex(1);
        if (m_recordWidget) m_recordWidget->openProjectDialog();
    });
    fileMenu->addSeparator();
    fileMenu->addAction(tr("&Save Project"), this, [this]() {
        if (m_recordWidget) m_recordWidget->saveProjectDialog(false);
    });
    fileMenu->addAction(tr("Save Project &As..."), this, [this]() {
        if (m_recordWidget) m_recordWidget->saveProjectDialog(true);
    });
    fileMenu->addSeparator();
    fileMenu->addAction(tr("Load Track to &Deck..."), this, [this]() {
        m_modeComboBox->setCurrentIndex(0);
        if (m_djWidget) m_djWidget->loadTrackDialog(1);
    });
    fileMenu->addAction(tr("&Import Audio to Track..."), this, [this]() {
        m_modeComboBox->setCurrentIndex(1);
        if (m_recordWidget) m_recordWidget->importAudioDialog();
    });
    fileMenu->addAction(tr("&Export Audio Mixdown..."), this, [this]() {
        if (m_recordWidget) m_recordWidget->exportAudioDialog();
    });
    fileMenu->addSeparator();
    fileMenu->addAction(tr("E&xit"), this, &QMainWindow::close);

    auto* modeMenu = menuBar()->addMenu(tr("&Mode"));
    modeMenu->addAction(tr("&DJ Mode"), this, [this]() { m_modeComboBox->setCurrentIndex(0); });
    modeMenu->addAction(tr("&Recording Mode"), this, [this]() { m_modeComboBox->setCurrentIndex(1); });

    auto* audioMenu = menuBar()->addMenu(tr("&Audio"));
    m_audioSettingsAction = audioMenu->addAction(tr("Audio &Settings..."), this, [this]() {
        openSettingsDialog(0);
    });
    m_mixcastSettingsAction = audioMenu->addAction(tr("&Mixcast 4 Surface..."), this, &MainWindow::openMixcastPanel);
    audioMenu->addSeparator();
    audioMenu->addAction(tr("Play 440 Hz &Test Tone"), this, [this]() {
        if (m_audioEngine) m_audioEngine->playTestTone(600, 440.0);
    });

    auto* streamingMenu = menuBar()->addMenu(tr("&Streaming"));
    streamingMenu->addAction(tr("&Spotify Login"), this, []() {
        SpotifyManager::instance().auth()->authenticate();
    });
    streamingMenu->addAction(tr("&Tidal Login"), this, []() {
        TidalManager::instance().authenticate();
    });
    streamingMenu->addSeparator();
    streamingMenu->addAction(tr("Streaming &Settings..."), this, [this]() {
        openSettingsDialog(2);
    });

    auto* viewMenu = menuBar()->addMenu(tr("&View"));
    viewMenu->addAction(tr("&Full Screen"), this, [this]() {
        setWindowState(windowState() ^ Qt::WindowFullScreen);
    });

    auto* helpMenu = menuBar()->addMenu(tr("&Help"));
    helpMenu->addAction(tr("&Repository & Docs"), this, []() {
        QDesktopServices::openUrl(QUrl("https://github.com/LeoGoettlinger/Soundcore-Engine"));
    });
    helpMenu->addAction(tr("&Report Issue"), this, []() {
        QDesktopServices::openUrl(QUrl("https://github.com/LeoGoettlinger/Soundcore-Engine/issues"));
    });
    helpMenu->addSeparator();
    helpMenu->addAction(tr("&About"), this, [this]() {
        QMessageBox::about(this, tr("About Soundcore Engine"),
            tr("Soundcore Engine v1.0.4\n"
               "DJ + Multi-Track Recording Hybrid Application\n"
               "PortAudio + FFmpeg + Qt6 + TASCAM Mixcast 4"));
    });
}

void MainWindow::setupToolBar()
{
    auto* toolBar = addToolBar(tr("Main Toolbar"));
    toolBar->setMovable(false);
    toolBar->setIconSize(QSize(22, 22));

    m_modeComboBox = new QComboBox();
    m_modeComboBox->setObjectName("applicationMode");
    m_modeComboBox->addItem(tr("DJ Mode"));
    m_modeComboBox->addItem(tr("Recording Mode"));
    m_modeComboBox->setMinimumWidth(160);
    m_modeComboBox->setMaximumWidth(210);
    m_modeComboBox->setToolTip(tr("Switch between DJ and Recording modes"));

    toolBar->addWidget(m_modeComboBox);
    toolBar->addSeparator();

    toolBar->addAction(style()->standardIcon(QStyle::SP_MediaPlay), tr("Play"), this, [this]() {
        if (m_currentMode == AppMode::DJ && m_djWidget) m_djWidget->playOrPauseActive();
        else if (m_recordWidget) m_recordWidget->togglePlay();
    });
    auto* pauseAction = toolBar->addAction(style()->standardIcon(QStyle::SP_MediaPause), tr("Pause"), this, [this]() {
        if (m_currentMode == AppMode::DJ && m_djWidget) m_djWidget->pauseAll();
        else if (m_recordWidget) m_recordWidget->pausePlayback();
    });
    pauseAction->setObjectName("toolbarPause");
    toolBar->addAction(style()->standardIcon(QStyle::SP_MediaStop), tr("Stop"), this, [this]() {
        if (m_currentMode == AppMode::DJ && m_djWidget) m_djWidget->stopAll();
        else if (m_recordWidget) m_recordWidget->stopTransport();
    });
    toolBar->addSeparator();

    toolBar->addAction(style()->standardIcon(QStyle::SP_DialogSaveButton), tr("Record"), this, [this]() {
        if (m_currentMode == AppMode::DJ && m_djWidget) m_djWidget->toggleRecordMix();
        else if (m_recordWidget) m_recordWidget->toggleRecord();
    });
    toolBar->addSeparator();

    toolBar->addAction(tr("Mixcast 4"), this, &MainWindow::openMixcastPanel);
    toolBar->addAction(tr("Settings"), this, [this]() { openSettingsDialog(0); });
}

void MainWindow::setupStatusBar()
{
    m_statusLabel = new QLabel(tr("Ready"));
    m_statusLabel->setObjectName("applicationStatus");
    m_statusLabel->setMinimumWidth(200);
    statusBar()->addWidget(m_statusLabel, 1);

    m_latencyLabel = new QLabel("Latency: -- ms");
    m_latencyLabel->setMinimumWidth(120);
    statusBar()->addPermanentWidget(m_latencyLabel);

    m_sampleRateLabel = new QLabel("Sample Rate: -- Hz");
    m_sampleRateLabel->setMinimumWidth(150);
    statusBar()->addPermanentWidget(m_sampleRateLabel);

    QLabel* mixcastLabel = new QLabel("Mixcast: Disconnected");
    mixcastLabel->setMinimumWidth(160);
    mixcastLabel->setObjectName("mixcastStatus");
    statusBar()->addPermanentWidget(mixcastLabel);
}

void MainWindow::openSettingsDialog(int tabIndex)
{
    SettingsDialog dlg(m_mixxxIntegration, this);
    dlg.setCurrentTab(tabIndex);
    dlg.exec();
}

void MainWindow::openMixcastPanel()
{
    MixcastPanel dlg(this);
    dlg.exec();
}

void MainWindow::loadSettings()
{
    SettingsManager& settings = SettingsManager::instance();
    settings.load();

    QSettings appSettings;
    restoreGeometry(appSettings.value("window/geometry").toByteArray());
    restoreState(appSettings.value("window/state").toByteArray());

    QString theme = settings.theme();
    if (theme == "dark") {
        QFile qssFile(":/themes/dark.qss");
        if (qssFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
            qApp->setStyleSheet(QString::fromUtf8(qssFile.readAll()));
        }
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
    if (m_audacityIntegration && m_audacityIntegration->isRecording()) {
        QMessageBox::StandardButton reply = QMessageBox::question(this, tr("Confirm Exit"),
            tr("Recording is currently in progress. Stop and exit?"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (reply != QMessageBox::Yes) {
            event->ignore();
            return;
        }
    }

    if (m_mixxxIntegration && m_mixxxIntegration->isRecording()) {
        const auto reply = QMessageBox::question(this, tr("Confirm Exit"),
            tr("DJ mix recording is currently in progress. Stop and exit?"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (reply != QMessageBox::Yes) {
            event->ignore();
            return;
        }
    }

    if (m_recordWidget && !m_recordWidget->confirmProjectChange()) {
        event->ignore();
        return;
    }
    // Finalize only after all other exit prompts have been accepted. A failure
    // must be shown while the window is still open, not during destruction.
    if (m_mixxxIntegration && !m_mixxxIntegration->stopRecording()) {
        QMessageBox::warning(this, tr("DJ mix recording failed"),
            tr("The DJ mix could not be finalized and may be incomplete. "
               "The application will remain open; see the status message for details."));
        event->ignore();
        return;
    }
    // Discard can be chosen while capture is still running. Do not stop it
    // until all exit confirmations and DJ finalization have succeeded.
    if (m_audacityIntegration && m_audacityIntegration->isRecording())
        m_audacityIntegration->stopRecording();
    saveSettings();
    event->accept();
}

void MainWindow::onModeChanged(int index)
{
    if (index != 0 && index != 1) return;
    m_audioEngine->setMode(index == 0 ? AudioEngine::Mode::DJ : AudioEngine::Mode::Recording);
    // A signal handler can request a different mode during the transition.
    // Always reflect the engine's actual result, including no-op requests.
    syncModeUi(m_audioEngine->getMode() == AudioEngine::Mode::DJ ? 0 : 1);
}

void MainWindow::syncModeUi(int index)
{
    m_currentMode = index == 0 ? AppMode::DJ : AppMode::Recording;
    const QSignalBlocker blocker(m_modeComboBox);
    m_modeComboBox->setCurrentIndex(index);
    m_stackedWidget->setCurrentIndex(index);
    // The combo box already shows the mode; do not erase interruption or
    // encoder error messages while synchronizing the controls.
}

void MainWindow::applySavedAudioSettings()
{
    auto& settings = SettingsManager::instance();
    // Apply each setting once; unavailable device IDs remain preferences so a
    // temporary absence never silently replaces them with a different device.
    onAudioSettingChanged("audio/sampleRate", settings.sampleRate());
    onAudioSettingChanged("audio/bufferSize", settings.bufferSize());
    onAudioSettingChanged("audio/outputDevice", settings.outputDeviceId());
    onAudioSettingChanged("audio/inputDevice", settings.inputDeviceId());
    // Initialization may have failed before the saved rate or device was applied.
    if (!m_audioEngine->isProcessing() &&
        (!m_audioEngine->currentInputDeviceId().isEmpty() || !m_audioEngine->currentOutputDeviceId().isEmpty()))
        m_audioEngine->startProcessing();
}

void MainWindow::onAudioSettingChanged(const QString& key, const QVariant& value)
{
    bool accepted = true;
    if (key == "audio/sampleRate")
        accepted = m_audioEngine->setSampleRate(value.toDouble());
    else if (key == "audio/bufferSize")
        accepted = m_audioEngine->setBufferSize(value.toInt());
    else if (key == "audio/inputDevice") {
        const QString id = value.toString();
        if (id.isEmpty()) return;
        accepted = m_audioEngine->setInputDevice(id);
    } else if (key == "audio/outputDevice") {
        const QString id = value.toString();
        if (id.isEmpty()) return;
        accepted = m_audioEngine->setOutputDevice(id);
    } else return;
    if (!accepted)
        onErrorOccurred(tr("Audio setting '%1' could not be applied. The saved preference may differ from the active stream; check Audio Settings.").arg(key));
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
    QLabel* mixcastLabel = statusBar()->findChild<QLabel*>("mixcastStatus");
    if (mixcastLabel) {
        mixcastLabel->setText("Mixcast: Disconnected");
        mixcastLabel->setStyleSheet("color: #ffaa44;");
    }
}

void MainWindow::onErrorOccurred(const QString& message)
{
    m_statusLabel->setText(tr("Error: %1").arg(message));
    qWarning() << "Application error:" << message;
}
