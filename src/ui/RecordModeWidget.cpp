#include "RecordModeWidget.h"
#include "AudacityIntegration.h"
#include "WaveformWidget.h"
#include "TrackHeaderWidget.h"
#include "EffectsRackWidget.h"
#include "core/audio/AudioEngine.h"
#include "core/audio/RingBuffer.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QTableView>
#include <QStandardItemModel>
#include <QPushButton>
#include <QSlider>
#include <QLabel>
#include <QComboBox>
#include <QTabWidget>
#include <QToolBar>
#include <QMenuBar>
#include <QTimer>
#include <QFileDialog>
#include <QStandardPaths>
#include <QHeaderView>
#include <QStyle>
#include <QDebug>
#include <QApplication>
#include <QProgressBar>
#include <QMessageBox>

RecordModeWidget::RecordModeWidget(AudacityIntegration* audacity, QWidget* parent)
    : QWidget(parent), m_audacity(audacity)
{
    setupUi();

    m_meterTimer = new QTimer(this);
    m_meterTimer->setInterval(50); // 20Hz meter updates
    connect(m_meterTimer, &QTimer::timeout, this, &RecordModeWidget::updateLevelMeters);
}

RecordModeWidget::~RecordModeWidget() = default;

void RecordModeWidget::setAudioEngine(class AudioEngine* engine)
{
    m_audioEngine = engine;
    if (m_mainWaveform) m_mainWaveform->setAudioEngine(engine);
}

void RecordModeWidget::setupUi()
{
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    setupMenuBar();
    mainLayout->setMenuBar(m_menuBar);
    mainLayout->addWidget(m_toolBar);

    // Main splitter: Track headers (left) | Timeline (center) | Mixer (right)
    auto* mainSplitter = new QSplitter(Qt::Horizontal);
    mainLayout->addWidget(mainSplitter, 1);

    // Left: Track headers
    setupTrackHeaders();
    mainSplitter->addWidget(m_trackHeader);

    // Center: Timeline
    setupTimeline();
    mainSplitter->addWidget(m_timelineArea);

    // Right: Mixer
    setupMixer();
    mainSplitter->addWidget(m_mixerArea);

    mainSplitter->setSizes({200, 1000, 350});
    mainSplitter->setCollapsible(0, true);
    mainSplitter->setCollapsible(2, true);

    // Bottom: Transport bar
    setupTransport();
    mainLayout->addWidget(m_mixerArea); // Reuse m_mixerArea for transport? No, create separate
}

void RecordModeWidget::setupMenuBar()
{
    m_menuBar = new QMenuBar(this);

    // File
    auto* fileMenu = m_menuBar->addMenu(tr("&File"));
    fileMenu->addAction(tr("&New Project"), this, [](){});
    fileMenu->addAction(tr("&Open Project..."), this, [](){});
    fileMenu->addSeparator();
    fileMenu->addAction(tr("&Save"), this, [](){});
    fileMenu->addAction(tr("Save &As..."), this, [](){});
    fileMenu->addSeparator();
    fileMenu->addAction(tr("&Import Audio..."), this, [](){});
    fileMenu->addAction(tr("Export Audio..."), this, [this]() {
        QString file = QFileDialog::getSaveFileName(this, tr("Export Audio"),
            QStandardPaths::writableLocation(QStandardPaths::MusicLocation),
            tr("WAV (*.wav);;FLAC (*.flac);;MP3 (*.mp3);;OGG (*.ogg)"));
        if (!file.isEmpty()) {
            QString format = QFileInfo(file).suffix().toUpper();
            emit exportRequested(format);
        }
    });
    fileMenu->addSeparator();
    fileMenu->addAction(tr("E&xit"), qApp, &QApplication::quit);

    // Edit
    auto* editMenu = m_menuBar->addMenu(tr("&Edit"));
    editMenu->addAction(tr("&Undo"), this, [](){});
    editMenu->addAction(tr("&Redo"), this, [](){});
    editMenu->addSeparator();
    editMenu->addAction(tr("Cu&t"), this, [](){});
    editMenu->addAction(tr("&Copy"), this, [](){});
    editMenu->addAction(tr("&Paste"), this, [](){});
    editMenu->addAction(tr("&Delete"), this, [](){});
    editMenu->addSeparator();
    editMenu->addAction(tr("Select &All"), this, [](){});

    // Tracks
    auto* tracksMenu = m_menuBar->addMenu(tr("&Tracks"));
    tracksMenu->addAction(tr("&Add New Track"), this, [this]() { createTrack(m_trackCount + 1); });
    tracksMenu->addAction(tr("Add &Stereo Track"), this, [](){});
    tracksMenu->addAction(tr("Add &Mono Track"), this, [](){});
    tracksMenu->addSeparator();
    tracksMenu->addAction(tr("&Remove Tracks"), this, [](){});

    // Transport
    auto* transportMenu = m_menuBar->addMenu(tr("&Transport"));
    transportMenu->addAction(tr("&Play"), this, &RecordModeWidget::onPlayClicked);
    transportMenu->addAction(tr("&Record"), this, &RecordModeWidget::onRecordClicked);
    transportMenu->addAction(tr("&Stop"), this, &RecordModeWidget::onStopClicked);
    transportMenu->addSeparator();
    transportMenu->addAction(tr("&Loop"), this, [](){});

    // Toolbar
    m_toolBar = new QToolBar(this);
    m_toolBar->setIconSize(QSize(24, 24));
    m_toolBar->addAction(style()->standardIcon(QStyle::SP_MediaPlay), tr("Play"), this, &RecordModeWidget::onPlayClicked);
    m_toolBar->addAction(style()->standardIcon(QStyle::SP_DialogSaveButton), tr("Record"), this, &RecordModeWidget::onRecordClicked);
    m_toolBar->addAction(style()->standardIcon(QStyle::SP_MediaStop), tr("Stop"), this, &RecordModeWidget::onStopClicked);
    m_toolBar->addSeparator();
    m_toolBar->addAction(tr("Add Track"), this, [this]() { createTrack(m_trackCount + 1); });
}

void RecordModeWidget::setupTimeline()
{
    m_timelineArea = new QWidget();
    auto* layout = new QVBoxLayout(m_timelineArea);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Time ruler
    QWidget* rulerWidget = new QWidget();
    rulerWidget->setFixedHeight(30);
    rulerWidget->setStyleSheet("background: #252525; border-bottom: 1px solid #333;");
    layout->addWidget(rulerWidget);

    // Main waveform overview
    m_mainWaveform = new WaveformWidget();
    m_mainWaveform->setMinimumHeight(100);
    m_mainWaveform->setMaximumHeight(150);
    m_mainWaveform->setStyleSheet("background: #1a1a1a; border-bottom: 1px solid #333;");
    layout->addWidget(m_mainWaveform);

    // Track lanes
    auto* trackSplitter = new QSplitter(Qt::Vertical);
    layout->addWidget(trackSplitter, 1);

    // Track view (table with waveform per track)
    m_trackView = new QTableView();
    m_trackView->setShowGrid(false);
    m_trackView->verticalHeader()->setVisible(false);
    m_trackView->horizontalHeader()->setStretchLastSection(true);
    m_trackView->setAlternatingRowColors(true);
    m_trackView->setSelectionBehavior(QAbstractItemView::SelectRows);

    m_trackModel = new QStandardItemModel();
    m_trackModel->setHorizontalHeaderLabels({tr("Waveform"), tr("Clips")});
    m_trackView->setModel(m_trackModel);

    trackSplitter->addWidget(m_trackView);
    trackSplitter->setSizes({400});
}

void RecordModeWidget::setupTrackHeaders()
{
    m_trackHeader = new TrackHeaderWidget();
    m_trackHeader->setFixedWidth(200);
    connect(m_trackHeader, &TrackHeaderWidget::armChanged, this, &RecordModeWidget::onTrackArmChanged);
    connect(m_trackHeader, &TrackHeaderWidget::muteChanged, this, &RecordModeWidget::onTrackMuteChanged);
    connect(m_trackHeader, &TrackHeaderWidget::soloChanged, this, &RecordModeWidget::onTrackSoloChanged);
    connect(m_trackHeader, &TrackHeaderWidget::monitorChanged, this, &RecordModeWidget::onMonitorModeChanged);

    // Initialize with 14 tracks (Mixcast 4 channels)
    createTrack(14);
}

void RecordModeWidget::setupMixer()
{
    m_mixerArea = new QWidget();
    m_mixerArea->setFixedHeight(180);
    m_mixerArea->setStyleSheet("background: #1e1e1e; border-top: 1px solid #333;");

    auto* layout = new QHBoxLayout(m_mixerArea);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    // Track strips
    for (int i = 0; i < 14; ++i) {
        auto* strip = new QWidget();
        strip->setFixedWidth(100);
        auto* vLayout = new QVBoxLayout(strip);
        vLayout->setContentsMargins(4, 4, 4, 4);
        vLayout->setSpacing(4);

        // Input selector
        QComboBox* inputCombo = new QComboBox();
        inputCombo->addItems({"Mic 1", "Mic 2", "Mic 3", "Mic 4",
                             "USB 1", "USB 2", "Bluetooth", "Soundpad 1",
                             "Soundpad 2", "Soundpad 3", "Soundpad 4",
                             "Line In", "Mix-Minus L", "Mix-Minus R", "None"});
        inputCombo->setCurrentIndex(i);
        m_trackInputs.append(inputCombo);
        vLayout->addWidget(inputCombo);

        // Fader
        QSlider* fader = new QSlider(Qt::Vertical);
        fader->setRange(-60, 12); // dB
        fader->setValue(0);
        fader->setInvertedAppearance(true);
        fader->setFixedHeight(100);
        fader->setTickPosition(QSlider::TicksBothSides);
        fader->setTickInterval(12);
        m_trackFaders.append(fader);
        vLayout->addWidget(fader, 1);

        // Meter
        QProgressBar* meter = new QProgressBar();
        meter->setRange(0, 100);
        meter->setValue(0);
        meter->setTextVisible(false);
        meter->setFixedHeight(12);
        meter->setStyleSheet("QProgressBar { border: 1px solid #333; background: #1a1a1a; border-radius: 2px; }"
                             "QProgressBar::chunk { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #00ff00, stop:0.7 #ffff00, stop:1 #ff0000); border-radius: 2px; }");
        vLayout->addWidget(meter);

        // Controls
        auto* btnLayout = new QHBoxLayout();
        btnLayout->setSpacing(2);

        QPushButton* armBtn = new QPushButton("●");
        armBtn->setCheckable(true);
        armBtn->setFixedSize(24, 24);
        armBtn->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 2px; }"
                              "QPushButton:checked { background: #cc0000; }");
        connect(armBtn, &QPushButton::toggled, this, [this, i](bool on) { onTrackArmChanged(i, on); });
        m_trackArms.append(armBtn);
        btnLayout->addWidget(armBtn);

        QPushButton* muteBtn = new QPushButton("M");
        muteBtn->setCheckable(true);
        muteBtn->setFixedSize(24, 24);
        muteBtn->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 2px; }"
                               "QPushButton:checked { background: #ff6600; }");
        connect(muteBtn, &QPushButton::toggled, this, [this, i](bool on) { onTrackMuteChanged(i, on); });
        m_trackMutes.append(muteBtn);
        btnLayout->addWidget(muteBtn);

        QPushButton* soloBtn = new QPushButton("S");
        soloBtn->setCheckable(true);
        soloBtn->setFixedSize(24, 24);
        soloBtn->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 2px; }"
                               "QPushButton:checked { background: #00aa00; }");
        connect(soloBtn, &QPushButton::toggled, this, [this, i](bool on) { onTrackSoloChanged(i, on); });
        m_trackSolos.append(soloBtn);
        btnLayout->addWidget(soloBtn);

        vLayout->addLayout(btnLayout);

        // Monitor mode
        QComboBox* monitorCombo = new QComboBox();
        monitorCombo->addItems({"Off", "Auto", "On"});
        monitorCombo->setCurrentIndex(1);
        connect(monitorCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, i](int mode) {
            onMonitorModeChanged(i, mode);
        });
        m_trackMonitors.append(monitorCombo);
        vLayout->addWidget(monitorCombo);

        // Track name
        QLabel* nameLabel = new QLabel(QString("Track %1").arg(i + 1));
        nameLabel->setAlignment(Qt::AlignCenter);
        nameLabel->setStyleSheet("font-size: 10px; color: #888;");
        vLayout->addWidget(nameLabel);

        layout->addWidget(strip);
    }

    layout->addStretch();

    // Master fader
    auto* masterStrip = new QWidget();
    masterStrip->setFixedWidth(100);
    auto* masterLayout = new QVBoxLayout(masterStrip);
    masterLayout->setContentsMargins(4, 4, 4, 4);
    masterLayout->setSpacing(4);

    QLabel* masterLabel = new QLabel("MASTER");
    masterLabel->setAlignment(Qt::AlignCenter);
    masterLabel->setStyleSheet("font-weight: bold; font-size: 11px;");
    masterLayout->addWidget(masterLabel);

    m_masterFader = new QSlider(Qt::Vertical);
    m_masterFader->setRange(-60, 12);
    m_masterFader->setValue(0);
    m_masterFader->setInvertedAppearance(true);
    m_masterFader->setFixedHeight(100);
    masterLayout->addWidget(m_masterFader, 1);

    // Master meter (stereo)
    QProgressBar* masterMeterL = new QProgressBar();
    masterMeterL->setRange(0, 100);
    masterMeterL->setValue(0);
    masterMeterL->setTextVisible(false);
    masterMeterL->setFixedHeight(12);
    masterMeterL->setStyleSheet("QProgressBar { border: 1px solid #333; background: #1a1a1a; border-radius: 2px; }"
                                "QProgressBar::chunk { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #00ff00, stop:0.7 #ffff00, stop:1 #ff0000); border-radius: 2px; }");
    masterLayout->addWidget(masterMeterL);

    QProgressBar* masterMeterR = new QProgressBar();
    masterMeterR->setRange(0, 100);
    masterMeterR->setValue(0);
    masterMeterR->setTextVisible(false);
    masterMeterR->setFixedHeight(12);
    masterMeterR->setStyleSheet("QProgressBar { border: 1px solid #333; background: #1a1a1a; border-radius: 2px; }"
                                "QProgressBar::chunk { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #00ff00, stop:0.7 #ffff00, stop:1 #ff0000); border-radius: 2px; }");
    masterLayout->addWidget(masterMeterR);

    layout->addWidget(masterStrip);
}

void RecordModeWidget::setupTransport()
{
    // Transport bar is part of m_mixerArea in this simplified version
    // In a full implementation, this would be a separate widget at the bottom
}

void RecordModeWidget::createTrack(int trackCount)
{
    m_trackCount = trackCount;

    // Add rows to track model
    while (m_trackModel->rowCount() < trackCount) {
        int row = m_trackModel->rowCount();
        QList<QStandardItem*> items;
        items << new QStandardItem(); // Waveform placeholder
        items << new QStandardItem(); // Clips
        for (auto* item : items) item->setEditable(false);
        m_trackModel->appendRow(items);
    }

    // Update track header
    if (m_trackHeader) {
        m_trackHeader->setTrackCount(trackCount);
    }
}

void RecordModeWidget::onRecordClicked()
{
    if (!m_recording) {
        // Start recording on armed tracks
        bool anyArmed = false;
        for (int i = 0; i < m_trackArms.size(); ++i) {
            if (m_trackArms[i]->isChecked()) {
                anyArmed = true;
                break;
            }
        }

        if (!anyArmed) {
            // Auto-arm first track
            m_trackArms[0]->setChecked(true);
        }

        if (m_audacity) {
            m_audacity->startRecording();
        }
        m_recording = true;
        m_playing = true;
        m_meterTimer->start();
        emit recordingStarted();

        if (m_recordButton) {
            m_recordButton->setText("■");
            m_recordButton->setStyleSheet("background: #cc0000; color: white;");
        }
    } else {
        if (m_audacity) {
            m_audacity->stopRecording();
        }
        m_recording = false;
        m_meterTimer->stop();
        emit recordingStopped();

        if (m_recordButton) {
            m_recordButton->setText("● REC");
            m_recordButton->setStyleSheet("");
        }
    }
}

void RecordModeWidget::onPlayClicked()
{
    m_playing = !m_playing;
    if (m_audacity) {
        if (m_playing) m_audacity->play();
        else m_audacity->pause();
    }
    if (m_playButton) {
        m_playButton->setIcon(style()->standardIcon(m_playing ? QStyle::SP_MediaPause : QStyle::SP_MediaPlay));
    }
}

void RecordModeWidget::onStopClicked()
{
    m_playing = false;
    m_recording = false;
    if (m_audacity) m_audacity->stop();
    m_meterTimer->stop();

    if (m_playButton) {
        m_playButton->setIcon(style()->standardIcon(QStyle::SP_MediaPlay));
    }
    if (m_recordButton) {
        m_recordButton->setText("● REC");
        m_recordButton->setStyleSheet("");
    }
}

void RecordModeWidget::onTrackArmChanged(int track, bool armed)
{
    if (track >= 0 && track < m_trackArms.size()) {
        m_trackArms[track]->blockSignals(true);
        m_trackArms[track]->setChecked(armed);
        m_trackArms[track]->blockSignals(false);

        if (m_audacity) {
            m_audacity->setTrackArmed(track, armed);
        }
    }
}

void RecordModeWidget::onTrackMuteChanged(int track, bool muted)
{
    if (track >= 0 && track < m_trackMutes.size()) {
        m_trackMutes[track]->blockSignals(true);
        m_trackMutes[track]->setChecked(muted);
        m_trackMutes[track]->blockSignals(false);

        if (m_audacity) {
            m_audacity->setTrackMute(track, muted);
        }
    }
}

void RecordModeWidget::onTrackSoloChanged(int track, bool solo)
{
    if (track >= 0 && track < m_trackSolos.size()) {
        m_trackSolos[track]->blockSignals(true);
        m_trackSolos[track]->setChecked(solo);
        m_trackSolos[track]->blockSignals(false);

        if (m_audacity) {
            m_audacity->setTrackSolo(track, solo);
        }
    }
}

void RecordModeWidget::onMonitorModeChanged(int track, int mode)
{
    if (m_audacity) {
        m_audacity->setTrackMonitor(track, mode);
    }
}

void RecordModeWidget::updateTransportState()
{
    // Update UI based on Audacity state
}

void RecordModeWidget::updateLevelMeters()
{
    if (!m_audioEngine)
        return;

    // Read levels from audio engine's mix buffer
    // This would be connected to actual audio input buffers per track
    // For now, simulate
    static int frame = 0;
    frame++;

    for (int i = 0; i < m_trackFaders.size(); ++i) {
        // Find the progress bar in the track strip
        // This is simplified - in reality, store meter widgets
    }
}