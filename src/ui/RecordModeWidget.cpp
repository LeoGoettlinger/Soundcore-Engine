#include "RecordModeWidget.h"
#include "AudacityIntegration.h"
#include "EffectsRackWidget.h"
#include "TrackHeaderWidget.h"
#include "WaveformWidget.h"
#include "core/audio/AudioEngine.h"
#include <QApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QMessageBox>
#include <QProgressBar>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStyle>
#include <QDebug>
#include <algorithm>
#include <cmath>

RecordModeWidget::RecordModeWidget(AudacityIntegration* audacity, QWidget* parent)
    : QWidget(parent), m_audacity(audacity)
{
    setupUi();

    m_meterTimer = new QTimer(this);
    m_meterTimer->setInterval(50);
    connect(m_meterTimer, &QTimer::timeout, this, &RecordModeWidget::updateLevelMeters);

    if (m_audacity) {
        connect(m_audacity, &AudacityIntegration::positionChanged, this, [this](double pos) {
            if (m_mainWaveform) m_mainWaveform->setPlayheadPosition(pos);
            if (m_timeLabel) {
                double totalSec = m_audacity->duration();
                double curSec = pos * totalSec;
                int mins = static_cast<int>(curSec) / 60;
                double secs = curSec - mins * 60;
                m_timeLabel->setText(QString("%1:%2")
                    .arg(mins, 2, 10, QChar('0'))
                    .arg(secs, 4, 'f', 1, QChar('0')));
            }
        });
        auto projectChanged = [this]() {
            m_selectedTrack = 0;
            if (m_mainWaveform) m_mainWaveform->clear();
            refreshTrackState();
        };
        connect(m_audacity, &AudacityIntegration::projectCreated, this, projectChanged);
        connect(m_audacity, &AudacityIntegration::projectOpened, this, projectChanged);
        connect(m_audacity, &AudacityIntegration::trackAdded, this, &RecordModeWidget::refreshTrackState);
        connect(m_audacity, &AudacityIntegration::trackRemoved, this, [this](int track) {
            if (track < m_selectedTrack) --m_selectedTrack;
            refreshTrackState();
        });
        connect(m_audacity, &AudacityIntegration::tracksRestored, this, &RecordModeWidget::refreshTrackState);
        refreshTrackState();
        connect(m_audacity, &AudacityIntegration::trackWaveformChanged, this, [this](int track) {
            if (track == m_selectedTrack) refreshSelectedTrackWaveform();
            if (track >= 0 && track < m_trackModel->rowCount()) {
                m_trackModel->item(track, 0)->setText(m_audacity->trackName(track));
                m_trackModel->item(track, 1)->setText(QString("%1 s").arg(m_audacity->duration(), 0, 'f', 1));
            }
            if (m_trackHeader) {
                m_trackHeader->setTrackName(track, m_audacity->trackName(track));
            }
        });
        connect(m_audacity, &AudacityIntegration::masterLevelsChanged, this, [this](float l, float r) {
            if (m_audioEngine && (!m_audioEngine->isProcessing() || m_audioEngine->getMode() != AudioEngine::Mode::Recording))
                l = r = 0.0f;
            if (m_masterMeterL) m_masterMeterL->setValue(qBound(0, static_cast<int>(l * 100.0f), 100));
            if (m_masterMeterR) m_masterMeterR->setValue(qBound(0, static_cast<int>(r * 100.0f), 100));
        });
        connect(m_audacity, &AudacityIntegration::levelMeterUpdate, this, [this](int track, float level) {
            if (m_audioEngine && (!m_audioEngine->isProcessing() || m_audioEngine->getMode() != AudioEngine::Mode::Recording))
                level = 0.0f;
            if (track >= 0 && track < m_trackMeters.size()) {
                m_trackMeters[track]->setValue(qBound(0, static_cast<int>(level * 100.0f), 100));
            }
        });
        connect(m_audacity, &AudacityIntegration::playbackStarted, this, [this]() {
            m_playing = true;
            if (m_playButton) m_playButton->setIcon(style()->standardIcon(QStyle::SP_MediaPause));
            m_meterTimer->start();
        });
        connect(m_audacity, &AudacityIntegration::playbackStopped, this, [this]() {
            m_playing = false;
            if (m_playButton) m_playButton->setIcon(style()->standardIcon(QStyle::SP_MediaPlay));
            m_meterTimer->stop();
            for (auto* meter : m_trackMeters) meter->setValue(0);
            if (m_masterMeterL) m_masterMeterL->setValue(0);
            if (m_masterMeterR) m_masterMeterR->setValue(0);
        });
        connect(m_audacity, &AudacityIntegration::trackArmedChanged, this, [this](int track, bool armed) {
            if (track >= 0 && track < m_trackArms.size()) {
                const QSignalBlocker blocker(m_trackArms[track]);
                m_trackArms[track]->setChecked(armed);
            }
            if (m_trackHeader) m_trackHeader->setTrackArmed(track, armed);
            if (track >= 0 && track < m_trackModel->rowCount())
                m_trackModel->item(track, 2)->setText(armed ? tr("Armed") : tr("Ready"));
        });
        connect(m_audacity, &AudacityIntegration::recordingStarted, this, [this]() {
            m_recording = true;
            if (m_recordButton) {
                m_recordButton->setChecked(true);
                m_recordButton->setText(tr("■ STOP REC"));
            }
            emit recordingStarted();
        });
        auto recordingEnded = [this]() {
            m_recording = false;
            if (m_recordButton) {
                m_recordButton->setChecked(false);
                m_recordButton->setText(tr("● REC"));
            }
            emit recordingStopped();
        };
        connect(m_audacity, &AudacityIntegration::recordingStopped, this, recordingEnded);
        connect(m_audacity, &AudacityIntegration::recordingPaused, this, recordingEnded);
        connect(m_audacity, &AudacityIntegration::errorOccurred, this, [this](const QString& msg) {
            emit statusMessage(msg);
        });
    }
}

RecordModeWidget::~RecordModeWidget() = default;

void RecordModeWidget::setAudioEngine(class AudioEngine* engine)
{
    QObject::disconnect(m_streamStopConnection);
    QObject::disconnect(m_modeChangeConnection);
    m_audioEngine = engine;
    if (m_mainWaveform) m_mainWaveform->setAudioEngine(engine);
    if (engine) {
        m_streamStopConnection = connect(engine, &AudioEngine::processingStopped, this, [this]() {
            if (!m_audacity) return;
            m_audacity->clearLiveMonitorMeters();
            if (!m_audacity->isRecording() && !m_audacity->isPlaying()) return;
            const bool recording = m_audacity->isRecording();
            m_audacity->pause(); // Preserve the playhead and captured samples.
            emit statusMessage(recording ? tr("Recording paused because the audio stream stopped.")
                                         : tr("Playback paused because the audio stream stopped."));
        });
        m_modeChangeConnection = connect(engine, &AudioEngine::modeChanged, this, [this](AudioEngine::Mode mode) {
            if (mode != AudioEngine::Mode::Recording && m_audacity) m_audacity->clearLiveMonitorMeters();
        });
    }
}

void RecordModeWidget::setupUi()
{
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    // Top transport + editing toolbar
    setupTransport();
    mainLayout->addWidget(m_transportBar);

    // Main splitter: Track headers (left) | Timeline (center) | Effects Rack (right)
    auto* mainSplitter = new QSplitter(Qt::Horizontal);
    mainLayout->addWidget(mainSplitter, 1);

    setupTimeline();
    setupTrackHeaders();

    m_effectsRack = new EffectsRackWidget(this);
    m_effectsRack->setMinimumWidth(220);
    m_effectsRack->setMaximumWidth(340);
    connect(m_effectsRack, &EffectsRackWidget::effectApplied, this, [this](int, const QString& fxName, const QMap<QString, QVariant>& params) {
        if (!m_audacity) return;
        if (m_audacity->applyEffect(m_selectedTrack, fxName, params)) {
            emit statusMessage(tr("Applied %1 to Track %2").arg(fxName).arg(m_selectedTrack + 1));
        }
    });

    mainSplitter->addWidget(m_trackHeader);
    mainSplitter->addWidget(m_timelineArea);
    mainSplitter->addWidget(m_effectsRack);

    mainSplitter->setSizes({210, 900, 260});
    mainSplitter->setCollapsible(0, true);
    mainSplitter->setCollapsible(2, true);

    // Bottom: Scrollable 14-channel mixer
    setupMixer();
    mainLayout->addWidget(m_mixerArea);
}

void RecordModeWidget::setupTransport()
{
    m_transportBar = new QWidget(this);
    m_transportBar->setFixedHeight(44);
    m_transportBar->setStyleSheet("background: #232323; border-bottom: 1px solid #333;");

    auto* layout = new QHBoxLayout(m_transportBar);
    layout->setContentsMargins(8, 4, 8, 4);
    layout->setSpacing(6);

    m_playButton = new QPushButton(tr("Play"), this);
    m_playButton->setIcon(style()->standardIcon(QStyle::SP_MediaPlay));
    connect(m_playButton, &QPushButton::clicked, this, &RecordModeWidget::onPlayClicked);
    layout->addWidget(m_playButton);

    m_stopButton = new QPushButton(tr("Stop"), this);
    m_stopButton->setIcon(style()->standardIcon(QStyle::SP_MediaStop));
    connect(m_stopButton, &QPushButton::clicked, this, &RecordModeWidget::onStopClicked);
    layout->addWidget(m_stopButton);

    m_recordButton = new QPushButton(tr("● REC"), this);
    m_recordButton->setCheckable(true);
    m_recordButton->setStyleSheet("QPushButton { background: #3a1a1a; color: #fff; border: 1px solid #663333; padding: 4px 12px; border-radius: 3px; }"
                                  "QPushButton:checked { background: #cc0000; color: #fff; }");
    connect(m_recordButton, &QPushButton::clicked, this, &RecordModeWidget::onRecordClicked);
    layout->addWidget(m_recordButton);

    m_timeLabel = new QLabel("00:00.0", this);
    m_timeLabel->setStyleSheet("font-family: monospace; font-size: 14px; font-weight: bold; color: #00ccff; padding: 0 10px;");
    layout->addWidget(m_timeLabel);

    layout->addSpacing(12);

    auto addActionBtn = [this, layout](const QString& text, auto slotFn) {
        auto* b = new QPushButton(text, this);
        connect(b, &QPushButton::clicked, this, slotFn);
        layout->addWidget(b);
    };

    addActionBtn(tr("Import..."), &RecordModeWidget::importAudioDialog);
    addActionBtn(tr("Export..."), &RecordModeWidget::exportAudioDialog);
    addActionBtn(tr("+ Track"), [this]() {
        if (m_audacity) m_audacity->addTrack(2);
    });
    addActionBtn(tr("Undo"), [this]() { if (m_audacity) m_audacity->undo(); });
    addActionBtn(tr("Redo"), [this]() { if (m_audacity) m_audacity->redo(); });
    addActionBtn(tr("Cut"), [this]() { if (m_audacity) m_audacity->cut(); });
    addActionBtn(tr("Copy"), [this]() { if (m_audacity) m_audacity->copy(); });
    addActionBtn(tr("Paste"), [this]() { if (m_audacity) m_audacity->paste(); });
    addActionBtn(tr("Normalize"), [this]() {
        if (m_audacity) m_audacity->applyEffect(m_selectedTrack, "Normalize");
    });

    layout->addStretch();

    auto* fxToggle = new QPushButton(tr("Effects"), this);
    fxToggle->setCheckable(true);
    fxToggle->setChecked(true);
    connect(fxToggle, &QPushButton::toggled, this, [this](bool on) {
        if (m_effectsRack) m_effectsRack->setVisible(on);
    });
    layout->addWidget(fxToggle);
}

void RecordModeWidget::setupTimeline()
{
    m_timelineArea = new QWidget();
    auto* layout = new QVBoxLayout(m_timelineArea);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_mainWaveform = new WaveformWidget();
    m_mainWaveform->setMinimumHeight(130);
    m_mainWaveform->setMaximumHeight(200);
    m_mainWaveform->setStyleSheet("background: #1a1a1a; border-bottom: 1px solid #333;");
    connect(m_mainWaveform, &WaveformWidget::positionClicked, this, [this](double pos) {
        if (m_audacity) m_audacity->setPosition(pos);
    });
    connect(m_mainWaveform, &WaveformWidget::selectionChanged, this, [this](double s, double e) {
        if (m_audacity) m_audacity->setSelection(m_selectedTrack, s, e);
    });
    layout->addWidget(m_mainWaveform);

    m_trackView = new QTableView();
    m_trackView->setShowGrid(false);
    m_trackView->verticalHeader()->setVisible(false);
    m_trackView->horizontalHeader()->setStretchLastSection(true);
    m_trackView->setAlternatingRowColors(true);
    m_trackView->setSelectionBehavior(QAbstractItemView::SelectRows);

    m_trackModel = new QStandardItemModel();
    m_trackModel->setHorizontalHeaderLabels({tr("Track"), tr("Length"), tr("Status")});
    m_trackView->setModel(m_trackModel);

    connect(m_trackView->selectionModel(), &QItemSelectionModel::currentRowChanged,
            this, [this](const QModelIndex& cur, const QModelIndex&) {
                if (cur.isValid()) {
                    m_selectedTrack = cur.row();
                    if (m_audacity) m_audacity->setSelectedTrack(m_selectedTrack);
                    refreshSelectedTrackWaveform();
                }
            });

    layout->addWidget(m_trackView, 1);
}

void RecordModeWidget::setupTrackHeaders()
{
    m_trackHeader = new TrackHeaderWidget();
    m_trackHeader->setFixedWidth(210);
    connect(m_trackHeader, &TrackHeaderWidget::armChanged, this, &RecordModeWidget::onTrackArmChanged);
    connect(m_trackHeader, &TrackHeaderWidget::muteChanged, this, &RecordModeWidget::onTrackMuteChanged);
    connect(m_trackHeader, &TrackHeaderWidget::soloChanged, this, &RecordModeWidget::onTrackSoloChanged);
    connect(m_trackHeader, &TrackHeaderWidget::monitorChanged, this, &RecordModeWidget::onMonitorModeChanged);

    createTrack(14);
}

void RecordModeWidget::setupMixer()
{
    m_mixerArea = new QWidget();
    m_mixerArea->setFixedHeight(210);
    m_mixerArea->setStyleSheet("background: #1e1e1e; border-top: 1px solid #333;");

    auto* outerLayout = new QHBoxLayout(m_mixerArea);
    outerLayout->setContentsMargins(4, 4, 4, 4);
    outerLayout->setSpacing(6);

    auto* scrollArea = new QScrollArea(m_mixerArea);
    scrollArea->setWidgetResizable(true);
    scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scrollArea->setStyleSheet("QScrollArea { border: none; background: transparent; }");

    auto* stripContainer = new QWidget();
    auto* layout = new QHBoxLayout(stripContainer);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(6);

    for (int i = 0; i < 14; ++i) {
        auto* strip = new QWidget();
        m_trackStrips.append(strip);
        strip->setFixedWidth(92);
        strip->setStyleSheet("background: #252525; border: 1px solid #333; border-radius: 3px;");
        auto* vLayout = new QVBoxLayout(strip);
        vLayout->setContentsMargins(4, 4, 4, 4);
        vLayout->setSpacing(3);

        QComboBox* inputCombo = new QComboBox();
        inputCombo->addItems({"Mic 1", "Mic 2", "Mic 3", "Mic 4",
                              "USB 1", "USB 2", "BT", "Pad 1",
                              "Pad 2", "Pad 3", "Pad 4",
                              "Line", "Mix-L", "Mix-R"});
        inputCombo->setCurrentIndex(i);
        connect(inputCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, i](int ch) {
            if (m_audacity) m_audacity->setTrackInputChannel(i, ch);
        });
        m_trackInputs.append(inputCombo);
        vLayout->addWidget(inputCombo);

        QSlider* fader = new QSlider(Qt::Vertical);
        fader->setRange(-60, 12);
        fader->setValue(0);
        fader->setFixedHeight(75);
        connect(fader, &QSlider::valueChanged, this, [this, i](int db) {
            float lin = (db <= -60) ? 0.0f : std::pow(10.0f, db / 20.0f);
            if (m_audacity) m_audacity->setTrackVolume(i, lin);
        });
        m_trackFaders.append(fader);
        vLayout->addWidget(fader, 1, Qt::AlignHCenter);

        QProgressBar* meter = new QProgressBar();
        meter->setObjectName(QString("recordTrackMeter%1").arg(i));
        meter->setRange(0, 100);
        meter->setValue(0);
        meter->setTextVisible(false);
        meter->setFixedHeight(8);
        meter->setStyleSheet("QProgressBar { border: 1px solid #333; background: #111; }"
                             "QProgressBar::chunk { background: #00dd44; }");
        m_trackMeters.append(meter);
        vLayout->addWidget(meter);

        auto* btnLayout = new QHBoxLayout();
        btnLayout->setSpacing(2);

        QPushButton* armBtn = new QPushButton("●");
        armBtn->setCheckable(true);
        armBtn->setChecked(i < 4);
        armBtn->setFixedSize(22, 20);
        armBtn->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; }"
                              "QPushButton:checked { background: #cc0000; }");
        connect(armBtn, &QPushButton::toggled, this, [this, i](bool on) { onTrackArmChanged(i, on); });
        m_trackArms.append(armBtn);
        btnLayout->addWidget(armBtn);

        QPushButton* muteBtn = new QPushButton("M");
        muteBtn->setCheckable(true);
        muteBtn->setFixedSize(22, 20);
        muteBtn->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; }"
                               "QPushButton:checked { background: #ff6600; }");
        connect(muteBtn, &QPushButton::toggled, this, [this, i](bool on) { onTrackMuteChanged(i, on); });
        m_trackMutes.append(muteBtn);
        btnLayout->addWidget(muteBtn);

        QPushButton* soloBtn = new QPushButton("S");
        soloBtn->setCheckable(true);
        soloBtn->setFixedSize(22, 20);
        soloBtn->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; }"
                               "QPushButton:checked { background: #00aa00; }");
        connect(soloBtn, &QPushButton::toggled, this, [this, i](bool on) { onTrackSoloChanged(i, on); });
        m_trackSolos.append(soloBtn);
        btnLayout->addWidget(soloBtn);

        vLayout->addLayout(btnLayout);

        QComboBox* monitorCombo = new QComboBox();
        monitorCombo->addItems({"Off", "Auto", "On"});
        monitorCombo->setToolTip(tr("On routes live input to the master even when stopped. Use headphones to avoid feedback."));
        monitorCombo->setCurrentIndex(1);
        connect(monitorCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, i](int mode) {
            onMonitorModeChanged(i, mode);
        });
        m_trackMonitors.append(monitorCombo);
        vLayout->addWidget(monitorCombo);

        QLabel* nameLabel = new QLabel(QString("Track %1").arg(i + 1));
        m_trackNames.append(nameLabel);
        nameLabel->setAlignment(Qt::AlignCenter);
        nameLabel->setStyleSheet("font-size: 10px; color: #aaa;");
        vLayout->addWidget(nameLabel);

        layout->addWidget(strip);
    }

    scrollArea->setWidget(stripContainer);
    outerLayout->addWidget(scrollArea, 1);

    // Fixed Master strip on the right
    auto* masterStrip = new QWidget();
    masterStrip->setFixedWidth(96);
    masterStrip->setStyleSheet("background: #282828; border: 1px solid #444; border-radius: 3px;");
    auto* masterLayout = new QVBoxLayout(masterStrip);
    masterLayout->setContentsMargins(6, 6, 6, 6);
    masterLayout->setSpacing(4);

    QLabel* masterLabel = new QLabel("MASTER");
    masterLabel->setAlignment(Qt::AlignCenter);
    masterLabel->setStyleSheet("font-weight: bold; font-size: 11px;");
    masterLayout->addWidget(masterLabel);

    m_masterFader = new QSlider(Qt::Vertical);
    m_masterFader->setRange(-60, 12);
    m_masterFader->setValue(0);
    m_masterFader->setFixedHeight(110);
    connect(m_masterFader, &QSlider::valueChanged, this, [this](int db) {
        float lin = (db <= -60) ? 0.0f : std::pow(10.0f, db / 20.0f);
        if (m_audacity) m_audacity->setMasterVolume(lin);
    });
    masterLayout->addWidget(m_masterFader, 1, Qt::AlignHCenter);

    m_masterMeterL = new QProgressBar();
    m_masterMeterL->setObjectName("recordMasterMeterLeft");
    m_masterMeterL->setRange(0, 100);
    m_masterMeterL->setValue(0);
    m_masterMeterL->setTextVisible(false);
    m_masterMeterL->setFixedHeight(10);
    m_masterMeterL->setStyleSheet("QProgressBar { border: 1px solid #333; background: #111; }"
                                  "QProgressBar::chunk { background: #00dd44; }");
    masterLayout->addWidget(m_masterMeterL);

    m_masterMeterR = new QProgressBar();
    m_masterMeterR->setObjectName("recordMasterMeterRight");
    m_masterMeterR->setRange(0, 100);
    m_masterMeterR->setValue(0);
    m_masterMeterR->setTextVisible(false);
    m_masterMeterR->setFixedHeight(10);
    m_masterMeterR->setStyleSheet("QProgressBar { border: 1px solid #333; background: #111; }"
                                  "QProgressBar::chunk { background: #00dd44; }");
    masterLayout->addWidget(m_masterMeterR);

    outerLayout->addWidget(masterStrip);
}

void RecordModeWidget::createTrack(int trackCount)
{
    m_trackCount = trackCount;
    if (m_trackModel->rowCount() > trackCount) {
        m_trackModel->setRowCount(trackCount);
    }
    while (m_trackModel->rowCount() < trackCount) {
        int row = m_trackModel->rowCount();
        QList<QStandardItem*> items;
        items << new QStandardItem(tr("Track %1").arg(row + 1))
              << new QStandardItem("0.0 s")
              << new QStandardItem(row < 4 ? tr("Armed") : tr("Ready"));
        for (auto* item : items) item->setEditable(false);
        m_trackModel->appendRow(items);
    }
    if (m_trackHeader) {
        m_trackHeader->setTrackCount(trackCount);
        for (int i = 0; i < trackCount; ++i) {
            m_trackHeader->setTrackArmed(i, i < 4);
        }
    }
}

void RecordModeWidget::refreshTrackState()
{
    if (!m_audacity) return;
    const int count = m_audacity->trackCount();
    createTrack(count);
    m_selectedTrack = count > 0 ? std::clamp(m_selectedTrack, 0, count - 1) : 0;
    if (count > 0) {
        m_audacity->setSelectedTrack(m_selectedTrack);
        m_trackView->selectionModel()->setCurrentIndex(m_trackModel->index(m_selectedTrack, 0),
                                                        QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    }
    for (int i = 0; i < m_trackStrips.size(); ++i) {
        const bool exists = i < count;
        m_trackStrips[i]->setEnabled(exists);
        if (!exists) continue;
        const QSignalBlocker armBlocker(m_trackArms[i]);
        const QSignalBlocker muteBlocker(m_trackMutes[i]);
        const QSignalBlocker soloBlocker(m_trackSolos[i]);
        const QSignalBlocker inputBlocker(m_trackInputs[i]);
        const QSignalBlocker monitorBlocker(m_trackMonitors[i]);
        const QSignalBlocker faderBlocker(m_trackFaders[i]);
        const float volume = m_audacity->trackVolume(i);
        m_trackNames[i]->setText(m_audacity->trackName(i));
        m_trackArms[i]->setChecked(m_audacity->isTrackArmed(i));
        m_trackMutes[i]->setChecked(m_audacity->isTrackMuted(i));
        m_trackSolos[i]->setChecked(m_audacity->isTrackSolo(i));
        m_trackInputs[i]->setCurrentIndex(m_audacity->trackInputChannel(i));
        m_trackMonitors[i]->setCurrentIndex(m_audacity->trackMonitor(i));
        m_trackFaders[i]->setValue(volume > 0 ? qRound(20.0 * std::log10(volume)) : -60);
    }
    for (int i = 0; i < count; ++i) {
        const QString name = m_audacity->trackName(i);
        const bool armed = m_audacity->isTrackArmed(i);
        m_trackModel->item(i, 0)->setText(name);
        m_trackModel->item(i, 1)->setText(QString("%1 s").arg(m_audacity->duration(), 0, 'f', 1));
        m_trackModel->item(i, 2)->setText(armed ? tr("Armed") : tr("Ready"));
        m_trackHeader->setTrackName(i, name);
        m_trackHeader->setTrackArmed(i, armed);
        m_trackHeader->setTrackMuted(i, m_audacity->isTrackMuted(i));
        m_trackHeader->setTrackSolo(i, m_audacity->isTrackSolo(i));
        m_trackHeader->setTrackMonitor(i, m_audacity->trackMonitor(i));
    }
    refreshSelectedTrackWaveform();
}

void RecordModeWidget::refreshSelectedTrackWaveform()
{
    if (!m_audacity || !m_mainWaveform) return;
    QVector<float> peaks = m_audacity->getWaveformPeaks(m_selectedTrack, 600);
    m_mainWaveform->setWaveformData(peaks);
}

void RecordModeWidget::newProject()
{
    if (m_audacity && confirmProjectChange()) {
        const int rate = m_audioEngine ? static_cast<int>(m_audioEngine->sampleRate()) : 48000;
        m_audacity->createProject(rate, 2);
        m_audacity->setupMixcastRecording();
        refreshSelectedTrackWaveform();
    }
}

void RecordModeWidget::openProjectDialog()
{
    QString file = QFileDialog::getOpenFileName(this, tr("Open Project"),
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
        tr("Soundcore Projects (*.sceproj *.aup3);;All Files (*)"));
    if (!file.isEmpty() && m_audacity && confirmProjectChange()) {
        if (m_audacity->openProject(file)) {
            emit statusMessage(tr("Opened project: %1").arg(file));
        }
    }
}

bool RecordModeWidget::saveProjectDialog(bool saveAs)
{
    return saveProjectDialogImpl(saveAs, false);
}

bool RecordModeWidget::saveProjectDialogImpl(bool saveAs, bool stopCaptureBeforeSave)
{
    if (!m_audacity) return false;
    QString path = m_audacity->currentProjectPath();
    if (saveAs || path.isEmpty()) {
        path = QFileDialog::getSaveFileName(this, tr("Save Project"),
            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + "/project.sceproj",
            tr("Soundcore Project (*.sceproj)"));
        if (path.isEmpty()) return false;
    }
    // Choosing a destination can be cancelled; leave capture running until a
    // path is known, then freeze it before taking the project snapshot.
    if (stopCaptureBeforeSave && m_audacity->isRecording()) m_audacity->stopRecording();
    if (!m_audacity->saveProject(path)) return false;
    emit statusMessage(tr("Saved project: %1").arg(path));
    return true;
}

bool RecordModeWidget::confirmProjectChange()
{
    if (!m_audacity || (!m_audacity->isProjectModified() && !m_audacity->isRecording())) return true;
    const auto choice = QMessageBox::warning(this, tr("Unsaved recording project"),
        tr("Save the recording project before continuing? An active recording will be stopped."),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (choice == QMessageBox::Cancel) return false;
    if (choice == QMessageBox::Discard) return true;
    if (choice != QMessageBox::Save) return false;

    // A destination is chosen before capture is frozen for the final snapshot.
    if (!saveProjectDialogImpl(false, true)) return false;
    if (m_audacity->isProjectModified()) {
        emit statusMessage(tr("Project changed while saving; save it again before continuing."));
        return false;
    }
    return true;
}

void RecordModeWidget::importAudioDialog()
{
    QString file = QFileDialog::getOpenFileName(this, tr("Import Audio"),
        QStandardPaths::writableLocation(QStandardPaths::MusicLocation),
        tr("Audio Files (*.mp3 *.wav *.flac *.ogg *.opus *.m4a *.aac *.aiff);;All Files (*)"));
    if (!file.isEmpty() && m_audacity) {
        if (m_audacity->importAudio(m_selectedTrack, file, 0.0)) {
            refreshSelectedTrackWaveform();
            emit statusMessage(tr("Imported %1 to Track %2").arg(QFileInfo(file).fileName()).arg(m_selectedTrack + 1));
        }
    }
}

void RecordModeWidget::exportAudioDialog()
{
    QString file = QFileDialog::getSaveFileName(this, tr("Export Audio Mixdown"),
        QStandardPaths::writableLocation(QStandardPaths::MusicLocation) + "/recording.wav",
        tr("WAV (*.wav);;FLAC (*.flac);;MP3 (*.mp3);;OGG (*.ogg);;M4A (*.m4a)"));
    if (!file.isEmpty() && m_audacity) {
        QString format = QFileInfo(file).suffix().toUpper();
        if (format.isEmpty()) format = "WAV";
        if (m_audacity->exportAudio(file, format)) {
            emit exportRequested(format);
            emit statusMessage(tr("Exported audio to: %1").arg(file));
        }
    }
}

void RecordModeWidget::togglePlay() { onPlayClicked(); }
void RecordModeWidget::pausePlayback()
{
    if (m_audacity) m_audacity->pause();
}
void RecordModeWidget::stopTransport() { onStopClicked(); }
void RecordModeWidget::toggleRecord()
{
    if (m_recordButton) m_recordButton->click();
    else onRecordClicked();
}

void RecordModeWidget::onRecordClicked()
{
    if (!m_audacity) {
        if (m_recordButton) m_recordButton->setChecked(false);
        return;
    }
    if (m_audacity->isRecording()) {
        m_audacity->stopRecording();
    } else {
        if (m_audioEngine && (!m_audioEngine->isProcessing() || m_audioEngine->activeInputChannels() <= 0)) {
            if (m_recordButton) m_recordButton->setChecked(false);
            emit statusMessage(tr("Cannot record: no active audio input stream."));
            return;
        }
        if (!m_audacity->startRecording() && m_recordButton) m_recordButton->setChecked(false);
    }
}

void RecordModeWidget::onPlayClicked()
{
    if (!m_audacity) return;
    if (m_audacity->isPlaying()) m_audacity->pause();
    else if (m_audioEngine && (!m_audioEngine->isProcessing() || m_audioEngine->activeOutputChannels() <= 0))
        emit statusMessage(tr("Cannot play: no active audio output stream."));
    else m_audacity->play();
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
        m_recordButton->setChecked(false);
        m_recordButton->setText(tr("● REC"));
    }
    for (auto* m : m_trackMeters) m->setValue(0);
    if (m_masterMeterL) m_masterMeterL->setValue(0);
    if (m_masterMeterR) m_masterMeterR->setValue(0);
}

void RecordModeWidget::onTrackArmChanged(int track, bool armed)
{
    if (track >= 0 && track < m_trackArms.size()) {
        m_trackArms[track]->blockSignals(true);
        m_trackArms[track]->setChecked(armed);
        m_trackArms[track]->blockSignals(false);
    }
    if (m_trackHeader) {
        m_trackHeader->setTrackArmed(track, armed);
    }
    if (m_audacity) {
        m_audacity->setTrackArmed(track, armed);
    }
    if (track >= 0 && track < m_trackModel->rowCount()) {
        m_trackModel->item(track, 2)->setText(armed ? tr("Armed") : tr("Ready"));
    }
}

void RecordModeWidget::onTrackMuteChanged(int track, bool muted)
{
    if (track >= 0 && track < m_trackMutes.size()) {
        m_trackMutes[track]->blockSignals(true);
        m_trackMutes[track]->setChecked(muted);
        m_trackMutes[track]->blockSignals(false);
    }
    if (m_trackHeader) {
        m_trackHeader->setTrackMuted(track, muted);
    }
    if (m_audacity) {
        m_audacity->setTrackMute(track, muted);
    }
}

void RecordModeWidget::onTrackSoloChanged(int track, bool solo)
{
    if (track >= 0 && track < m_trackSolos.size()) {
        m_trackSolos[track]->blockSignals(true);
        m_trackSolos[track]->setChecked(solo);
        m_trackSolos[track]->blockSignals(false);
    }
    if (m_trackHeader) {
        m_trackHeader->setTrackSolo(track, solo);
    }
    if (m_audacity) {
        m_audacity->setTrackSolo(track, solo);
    }
}

void RecordModeWidget::onMonitorModeChanged(int track, int mode)
{
    if (track >= 0 && track < m_trackMonitors.size()) {
        m_trackMonitors[track]->blockSignals(true);
        m_trackMonitors[track]->setCurrentIndex(mode);
        m_trackMonitors[track]->blockSignals(false);
    }
    if (m_trackHeader) {
        m_trackHeader->setTrackMonitor(track, mode);
    }
    if (m_audacity) {
        m_audacity->setTrackMonitor(track, mode);
    }
}

void RecordModeWidget::updateLevelMeters()
{
    if (!m_audacity) return;
    for (int i = 0; i < m_trackMeters.size(); ++i) {
        float lvl = m_audioEngine && (!m_audioEngine->isProcessing() || m_audioEngine->getMode() != AudioEngine::Mode::Recording)
                        ? 0.0f : m_audacity->trackLevel(i);
        m_trackMeters[i]->setValue(qBound(0, static_cast<int>(lvl * 100.0f), 100));
    }
}
