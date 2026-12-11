#include "SettingsDialog.h"
#include "core/audio/AudioDevice.h"
#include "core/audio/AudioEngine.h"
#include "core/settings/SettingsManager.h"
#include "dj/MixxxIntegration.h"
#include "hardware/mixcast4/Mixcast4Manager.h"
#include "streaming/spotify/SpotifyManager.h"
#include "streaming/tidal/TidalManager.h"
#include <QApplication>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QVBoxLayout>

SettingsDialog::SettingsDialog(MixxxIntegration* mixxx, QWidget* parent)
    : QDialog(parent), m_mixxx(mixxx)
{
    setWindowTitle(tr("Soundcore Engine Settings"));
    setMinimumSize(620, 480);
    setupUi();
    loadFromSettings();
    updateStreamingStatus();

    connect(&SpotifyManager::instance(), &SpotifyManager::authenticated,
            this, &SettingsDialog::updateStreamingStatus);
    connect(&SpotifyManager::instance(), &SpotifyManager::authenticationFailed,
            this, [this](const QString& err) {
                updateStreamingStatus();
                QMessageBox::warning(this, tr("Spotify Login"), err);
            });
    connect(&TidalManager::instance(), &TidalManager::authenticated,
            this, &SettingsDialog::updateStreamingStatus);
    connect(&TidalManager::instance(), &TidalManager::authenticationFailed,
            this, [this](const QString& err) {
                updateStreamingStatus();
                QMessageBox::warning(this, tr("Tidal Login"), err);
            });
}

void SettingsDialog::setCurrentTab(int index)
{
    if (m_tabs && index >= 0 && index < m_tabs->count()) {
        m_tabs->setCurrentIndex(index);
    }
}

void SettingsDialog::setupUi()
{
    auto* mainLayout = new QVBoxLayout(this);

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(createAudioTab(), tr("Audio"));
    m_tabs->addTab(createLibraryTab(), tr("Library & UI"));
    m_tabs->addTab(createStreamingTab(), tr("Streaming (Spotify / Tidal)"));
    m_tabs->addTab(createMixcastTab(), tr("Mixcast 4"));
    mainLayout->addWidget(m_tabs, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::onAccept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &SettingsDialog::onApply);
    mainLayout->addWidget(buttons);
}

QWidget* SettingsDialog::createAudioTab()
{
    auto* w = new QWidget(this);
    auto* layout = new QVBoxLayout(w);

    auto* form = new QFormLayout();
    m_inputDeviceCombo = new QComboBox(w);
    m_inputDeviceCombo->setObjectName("audioInputDevice");
    m_outputDeviceCombo = new QComboBox(w);
    m_outputDeviceCombo->setObjectName("audioOutputDevice");
    m_sampleRateCombo = new QComboBox(w);
    m_sampleRateCombo->setObjectName("audioSampleRate");
    m_sampleRateCombo->addItems({"44100", "48000", "88200", "96000"});
    m_bufferSizeCombo = new QComboBox(w);
    m_bufferSizeCombo->setObjectName("audioBufferSize");
    m_bufferSizeCombo->addItems({"64", "128", "256", "512", "1024", "2048"});

    form->addRow(tr("Input Device:"), m_inputDeviceCombo);
    form->addRow(tr("Output Device:"), m_outputDeviceCombo);
    form->addRow(tr("Sample Rate (Hz):"), m_sampleRateCombo);
    form->addRow(tr("Buffer Size (frames):"), m_bufferSizeCombo);
    layout->addLayout(form);

    m_latencyInfoLabel = new QLabel(w);
    m_latencyInfoLabel->setStyleSheet("color: #aaa;");
    layout->addWidget(m_latencyInfoLabel);
    m_audioStatusLabel = new QLabel(w);
    m_audioStatusLabel->setObjectName("audioConfigurationStatus");
    m_audioStatusLabel->setWordWrap(true);
    layout->addWidget(m_audioStatusLabel);
    m_retryAudioButton = new QPushButton(tr("Retry saved audio settings"), w);
    m_retryAudioButton->setObjectName("retryAudioSettings");
    connect(m_retryAudioButton, &QPushButton::clicked, this, [this]() {
        auto& settings = SettingsManager::instance();
        // Request each retry explicitly; normal Apply does not reopen the same
        // unavailable device on every unrelated settings change.
        settings.setSampleRate(settings.sampleRate());
        settings.setBufferSize(settings.bufferSize());
        settings.setOutputDeviceId(settings.outputDeviceId());
        settings.setInputDeviceId(settings.inputDeviceId());
        auto& engine = AudioEngine::instance();
        if (!engine.isProcessing() &&
            (!engine.currentInputDeviceId().isEmpty() || !engine.currentOutputDeviceId().isEmpty()))
            engine.startProcessing();
        updateAudioStatus();
    });
    layout->addWidget(m_retryAudioButton, 0, Qt::AlignLeft);

    auto* testBtn = new QPushButton(tr("Test Audio Output (440 Hz Tone)"), w);
    connect(testBtn, &QPushButton::clicked, this, &SettingsDialog::onTestAudio);
    layout->addWidget(testBtn, 0, Qt::AlignLeft);

    layout->addStretch();
    return w;
}

QWidget* SettingsDialog::createLibraryTab()
{
    auto* w = new QWidget(this);
    auto* layout = new QVBoxLayout(w);

    auto* libGroup = new QGroupBox(tr("Music Library Folders"), w);
    auto* libLayout = new QVBoxLayout(libGroup);
    m_libraryPathsList = new QListWidget(libGroup);
    libLayout->addWidget(m_libraryPathsList);

    auto* btnRow = new QHBoxLayout();
    auto* addBtn = new QPushButton(tr("Add Folder..."), libGroup);
    auto* removeBtn = new QPushButton(tr("Remove"), libGroup);
    auto* rescanBtn = new QPushButton(tr("Rescan Library"), libGroup);
    connect(addBtn, &QPushButton::clicked, this, &SettingsDialog::onAddMusicFolder);
    connect(removeBtn, &QPushButton::clicked, this, &SettingsDialog::onRemoveMusicFolder);
    connect(rescanBtn, &QPushButton::clicked, this, &SettingsDialog::onRescanLibrary);
    btnRow->addWidget(addBtn);
    btnRow->addWidget(removeBtn);
    btnRow->addWidget(rescanBtn);
    btnRow->addStretch();
    libLayout->addLayout(btnRow);
    layout->addWidget(libGroup);

    auto* uiGroup = new QGroupBox(tr("Appearance & Startup"), w);
    auto* uiForm = new QFormLayout(uiGroup);
    m_startModeCombo = new QComboBox(uiGroup);
    m_startModeCombo->addItem(tr("DJ Mode"), true);
    m_startModeCombo->addItem(tr("Recording Mode"), false);
    m_themeCombo = new QComboBox(uiGroup);
    m_themeCombo->addItem(tr("System"), "system");
    m_themeCombo->addItem(tr("Dark"), "dark");
    uiForm->addRow(tr("Startup Mode:"), m_startModeCombo);
    uiForm->addRow(tr("Theme:"), m_themeCombo);
    layout->addWidget(uiGroup);

    return w;
}

QWidget* SettingsDialog::createStreamingTab()
{
    auto* w = new QWidget(this);
    auto* layout = new QVBoxLayout(w);

    // Spotify
    auto* spGroup = new QGroupBox(tr("Spotify (OAuth2 PKCE)"), w);
    auto* spForm = new QFormLayout(spGroup);
    m_spotifyClientId = new QLineEdit(spGroup);
    m_spotifyClientId->setPlaceholderText(tr("Spotify App Client ID"));
    m_spotifyClientSecret = new QLineEdit(spGroup);
    m_spotifyClientSecret->setEchoMode(QLineEdit::Password);
    m_spotifyClientSecret->setPlaceholderText(tr("Optional for PKCE"));
    m_spotifyRedirectUri = new QLineEdit(spGroup);
    m_spotifyRedirectUri->setPlaceholderText("http://127.0.0.1:8888/callback");

    auto* spRow = new QHBoxLayout();
    m_spotifyStatusLabel = new QLabel(tr("Not connected"), spGroup);
    m_spotifyAuthBtn = new QPushButton(tr("Login with Spotify"), spGroup);
    connect(m_spotifyAuthBtn, &QPushButton::clicked, this, [this]() {
        onApply();
        if (SpotifyManager::instance().isAuthenticated()) {
            SpotifyManager::instance().auth()->clearToken();
            updateStreamingStatus();
        } else {
            SpotifyManager::instance().auth()->authenticate();
        }
    });
    spRow->addWidget(m_spotifyStatusLabel, 1);
    spRow->addWidget(m_spotifyAuthBtn);

    spForm->addRow(tr("Client ID:"), m_spotifyClientId);
    spForm->addRow(tr("Client Secret:"), m_spotifyClientSecret);
    spForm->addRow(tr("Redirect URI:"), m_spotifyRedirectUri);
    spForm->addRow(tr("Status:"), spRow);
    layout->addWidget(spGroup);

    // Tidal
    auto* tdGroup = new QGroupBox(tr("Tidal (OAuth2 PKCE)"), w);
    auto* tdForm = new QFormLayout(tdGroup);
    m_tidalClientId = new QLineEdit(tdGroup);
    m_tidalClientId->setPlaceholderText(tr("Tidal App Client ID"));
    m_tidalClientSecret = new QLineEdit(tdGroup);
    m_tidalClientSecret->setEchoMode(QLineEdit::Password);
    m_tidalClientSecret->setPlaceholderText(tr("Optional for PKCE"));
    m_tidalCountryCode = new QLineEdit(tdGroup);
    m_tidalCountryCode->setMaxLength(4);
    m_tidalCountryCode->setPlaceholderText("US");

    auto* tdRow = new QHBoxLayout();
    m_tidalStatusLabel = new QLabel(tr("Not connected"), tdGroup);
    m_tidalAuthBtn = new QPushButton(tr("Login with Tidal"), tdGroup);
    connect(m_tidalAuthBtn, &QPushButton::clicked, this, [this]() {
        onApply();
        if (TidalManager::instance().isAuthenticated()) {
            TidalManager::instance().logout();
            updateStreamingStatus();
        } else {
            TidalManager::instance().authenticate();
        }
    });
    tdRow->addWidget(m_tidalStatusLabel, 1);
    tdRow->addWidget(m_tidalAuthBtn);

    tdForm->addRow(tr("Client ID:"), m_tidalClientId);
    tdForm->addRow(tr("Client Secret:"), m_tidalClientSecret);
    tdForm->addRow(tr("Country Code:"), m_tidalCountryCode);
    tdForm->addRow(tr("Status:"), tdRow);
    layout->addWidget(tdGroup);

    layout->addStretch();
    return w;
}

QWidget* SettingsDialog::createMixcastTab()
{
    auto* w = new QWidget(this);
    auto* layout = new QVBoxLayout(w);

    m_mixcastAutoConnect = new QCheckBox(tr("Auto-connect to TASCAM Mixcast 4 on startup"), w);
    layout->addWidget(m_mixcastAutoConnect);

    m_mixcastStatusLabel = new QLabel(w);
    bool connected = Mixcast4Manager::instance().isConnected();
    m_mixcastStatusLabel->setText(connected ? tr("Status: Connected") : tr("Status: Disconnected (using standard audio I/O)"));
    layout->addWidget(m_mixcastStatusLabel);

    auto* reconnectBtn = new QPushButton(tr("Scan / Reconnect Mixcast 4"), w);
    connect(reconnectBtn, &QPushButton::clicked, this, [this]() {
        Mixcast4Manager::instance().refreshDevices();
        bool conn = Mixcast4Manager::instance().isConnected();
        m_mixcastStatusLabel->setText(conn ? tr("Status: Connected") : tr("Status: Not found"));
    });
    layout->addWidget(reconnectBtn, 0, Qt::AlignLeft);

    layout->addStretch();
    return w;
}

void SettingsDialog::loadFromSettings()
{
    auto& engine = AudioEngine::instance();
    auto& sm = SettingsManager::instance();

    auto loadDevices = [this](QComboBox* combo, const QVector<AudioDevice>& devices,
                              const QString& saved, const QString& configured, bool input) {
        combo->clear();
        // A missing saved device must never be silently replaced on Apply.
        if (saved.isEmpty() && !configured.isEmpty())
            combo->addItem(tr("Current automatic device (%1)").arg(configured), QString());
        else if (saved.isEmpty())
            combo->addItem(tr("No preferred device"), QString());
        for (const auto& dev : devices)
            combo->addItem(QString("%1 (%2 ch)").arg(dev.name).arg(input ? dev.maxInputChannels : dev.maxOutputChannels), dev.id);
        int index = combo->findData(saved);
        if (index < 0) {
            combo->addItem(tr("Unavailable saved device (%1)").arg(saved), saved);
            index = combo->count() - 1;
        }
        combo->setCurrentIndex(index);
        combo->setToolTip(configured.isEmpty() ? tr("No device configured.")
                                                : tr("Configured device: %1").arg(configured));
    };
    loadDevices(m_inputDeviceCombo, engine.getInputDevices(), sm.inputDeviceId(), engine.currentInputDeviceId(), true);
    loadDevices(m_outputDeviceCombo, engine.getOutputDevices(), sm.outputDeviceId(), engine.currentOutputDeviceId(), false);
    auto selectNumber = [](QComboBox* combo, const QString& value) {
        int index = combo->findText(value);
        if (index < 0) { combo->addItem(value); index = combo->count() - 1; }
        combo->setCurrentIndex(index);
    };
    selectNumber(m_sampleRateCombo, QString::number(sm.sampleRate(), 'g', 15));
    selectNumber(m_bufferSizeCombo, QString::number(sm.bufferSize()));
    updateAudioStatus();

    m_libraryPathsList->clear();
    m_libraryPathsList->addItems(sm.musicLibraryPaths());
    m_startModeCombo->setCurrentIndex(sm.startInDjMode() ? 0 : 1);
    int themeIdx = m_themeCombo->findData(sm.theme());
    if (themeIdx >= 0) m_themeCombo->setCurrentIndex(themeIdx);

    m_spotifyClientId->setText(sm.spotifyClientId());
    m_spotifyClientSecret->setText(sm.spotifyClientSecret());
    m_spotifyRedirectUri->setText(sm.value("streaming/spotify/redirectUri", "http://127.0.0.1:8888/callback").toString());

    m_tidalClientId->setText(sm.tidalClientId());
    m_tidalClientSecret->setText(sm.tidalClientSecret());
    m_tidalCountryCode->setText(sm.value("streaming/tidal/countryCode", "US").toString());

    m_mixcastAutoConnect->setChecked(sm.mixcastAutoConnect());
}

void SettingsDialog::updateAudioStatus()
{
    auto& engine = AudioEngine::instance();
    auto& settings = SettingsManager::instance();
    QStringList warnings;
    if (!engine.isProcessing()) warnings << tr("Audio stream is stopped; configured settings are not active.");
    if (!settings.inputDeviceId().isEmpty() && settings.inputDeviceId() != engine.currentInputDeviceId())
        warnings << tr("Saved input device differs from the configured device.");
    if (!settings.outputDeviceId().isEmpty() && settings.outputDeviceId() != engine.currentOutputDeviceId())
        warnings << tr("Saved output device differs from the configured device.");
    if (engine.isProcessing() && !engine.currentInputDeviceId().isEmpty() && engine.activeInputChannels() == 0)
        warnings << tr("Input is unavailable; the stream is output-only.");
    if (settings.sampleRate() != engine.sampleRate() || settings.bufferSize() != engine.bufferSize())
        warnings << tr("Saved sample rate or buffer size differs from the running configuration.");
    const QString state = engine.isProcessing()
        ? tr("Running: %1 Hz, %2 frames; input %3 channels, output %4 channels.")
              .arg(engine.sampleRate()).arg(engine.bufferSize()).arg(engine.activeInputChannels()).arg(engine.activeOutputChannels())
        : tr("Configured: %1 Hz, %2 frames.").arg(engine.sampleRate()).arg(engine.bufferSize());
    m_audioStatusLabel->setText(warnings.isEmpty() ? state : state + "\n" + warnings.join("\n"));
    m_latencyInfoLabel->setText(tr("Current Round-Trip Latency: %1 ms")
                                    .arg(engine.getRoundTripLatency() * 1000.0, 0, 'f', 1));
}

void SettingsDialog::updateStreamingStatus()
{
    bool spAuth = SpotifyManager::instance().isAuthenticated();
    m_spotifyStatusLabel->setText(spAuth ? tr("Connected") : tr("Not connected"));
    m_spotifyStatusLabel->setStyleSheet(spAuth ? "color: #00cc44; font-weight: bold;" : "color: #aaa;");
    m_spotifyAuthBtn->setText(spAuth ? tr("Logout") : tr("Login with Spotify"));

    bool tdAuth = TidalManager::instance().isAuthenticated();
    m_tidalStatusLabel->setText(tdAuth ? tr("Connected") : tr("Not connected"));
    m_tidalStatusLabel->setStyleSheet(tdAuth ? "color: #00cc44; font-weight: bold;" : "color: #aaa;");
    m_tidalAuthBtn->setText(tdAuth ? tr("Logout") : tr("Login with Tidal"));
}

void SettingsDialog::onTestAudio()
{
    if (!AudioEngine::instance().playTestTone(600, 440.0))
        m_audioStatusLabel->setText(tr("Cannot play test tone: no active audio output stream."));
    else
        updateAudioStatus();
}

void SettingsDialog::onAddMusicFolder()
{
    QString dir = QFileDialog::getExistingDirectory(this, tr("Select Music Folder"));
    if (!dir.isEmpty()) {
        m_libraryPathsList->addItem(dir);
    }
}

void SettingsDialog::onRemoveMusicFolder()
{
    qDeleteAll(m_libraryPathsList->selectedItems());
}

void SettingsDialog::onRescanLibrary()
{
    QStringList dirs;
    for (int i = 0; i < m_libraryPathsList->count(); ++i) {
        dirs << m_libraryPathsList->item(i)->text();
    }
    SettingsManager::instance().setMusicLibraryPaths(dirs);
    if (m_mixxx) {
        m_mixxx->scanLibrary(dirs);
    }
}

void SettingsDialog::onApply()
{
    auto& sm = SettingsManager::instance();
    const bool changedAudio = m_inputDeviceCombo->currentData().toString() != sm.inputDeviceId()
        || m_outputDeviceCombo->currentData().toString() != sm.outputDeviceId()
        || m_sampleRateCombo->currentText().toDouble() != sm.sampleRate()
        || m_bufferSizeCombo->currentText().toInt() != sm.bufferSize();
    const QString input = m_inputDeviceCombo->currentData().toString();
    const QString output = m_outputDeviceCombo->currentData().toString();
    const double rate = m_sampleRateCombo->currentText().toDouble();
    const int buffer = m_bufferSizeCombo->currentText().toInt();
    if (input != sm.inputDeviceId()) sm.setInputDeviceId(input);
    if (output != sm.outputDeviceId()) sm.setOutputDeviceId(output);
    if (rate != sm.sampleRate()) sm.setSampleRate(rate);
    if (buffer != sm.bufferSize()) sm.setBufferSize(buffer);

    QStringList dirs;
    for (int i = 0; i < m_libraryPathsList->count(); ++i) {
        dirs << m_libraryPathsList->item(i)->text();
    }
    sm.setMusicLibraryPaths(dirs);
    sm.setStartInDjMode(m_startModeCombo->currentData().toBool());
    QString theme = m_themeCombo->currentData().toString();
    sm.setTheme(theme);
    if (theme == "dark") {
        QFile qssFile(":/themes/dark.qss");
        if (qssFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
            qApp->setStyleSheet(QString::fromUtf8(qssFile.readAll()));
        }
    } else {
        qApp->setStyleSheet(QString());
    }

    sm.setSpotifyClientId(m_spotifyClientId->text().trimmed());
    sm.setSpotifyClientSecret(m_spotifyClientSecret->text().trimmed());
    sm.setValue("streaming/spotify/redirectUri", m_spotifyRedirectUri->text().trimmed());

    sm.setTidalClientId(m_tidalClientId->text().trimmed());
    sm.setTidalClientSecret(m_tidalClientSecret->text().trimmed());
    sm.setValue("streaming/tidal/countryCode", m_tidalCountryCode->text().trimmed().toUpper());

    sm.setMixcastAutoConnect(m_mixcastAutoConnect->isChecked());
    sm.save();

    updateAudioStatus();
    if (changedAudio)
        m_audioStatusLabel->setText(m_audioStatusLabel->text() + "\n" +
            tr("Audio preferences are saved. Failed changes and inactive input are reported above; check the application status for errors."));
}

void SettingsDialog::onAccept()
{
    onApply();
    accept();
}
