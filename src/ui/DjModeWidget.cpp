#include "DjModeWidget.h"
#include "DeckWidget.h"
#include "EffectsPanel.h"
#include "LibraryBrowser.h"
#include "MixxxIntegration.h"
#include "StreamingBrowser.h"
#include "WaveformWidget.h"
#include "core/audio/AudioEngine.h"
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QDebug>

DjModeWidget::DjModeWidget(MixxxIntegration* mixxx, QWidget* parent)
    : QWidget(parent), m_mixxx(mixxx)
{
    setupUi();

    if (m_mixxx) {
        connect(m_mixxx, &MixxxIntegration::deckLoaded, this, &DjModeWidget::onMixxxDeckLoaded);
        connect(m_mixxx, &MixxxIntegration::deckPlayingChanged, this, &DjModeWidget::onMixxxDeckPlayingChanged);
        connect(m_mixxx, &MixxxIntegration::deckPositionChanged, this, &DjModeWidget::onMixxxDeckPositionChanged);
        connect(m_mixxx, &MixxxIntegration::deckRateChanged, this, [this](int deck, double rate) {
            if (deck < 1 || deck > 4 || !m_deckWidgets[deck - 1]) return;
            m_deckWidgets[deck - 1]->setRate(rate);
            if (m_mixxx->isDeckLoaded(deck)) m_deckWidgets[deck - 1]->setBpm(m_mixxx->estimatedBpm(deck) * rate);
        });
        connect(m_mixxx, &MixxxIntegration::crossfaderChanged, this, &DjModeWidget::onMixxxCrossfaderChanged);
        connect(m_mixxx, &MixxxIntegration::masterVolumeChanged, this, [this](float v) {
            if (m_masterVolume) {
                m_masterVolume->blockSignals(true);
                m_masterVolume->setValue(int(v * 100));
                m_masterVolume->blockSignals(false);
            }
        });
        connect(m_mixxx, &MixxxIntegration::masterLevelsChanged, this, [this](float l, float r) {
            // The DJ UI timer still runs when another mode owns the stream.
            if (m_audioEngine && (!m_audioEngine->isProcessing() || m_audioEngine->activeOutputChannels() <= 0 ||
                                  m_audioEngine->getMode() != AudioEngine::Mode::DJ))
                l = r = 0.0f;
            if (m_masterMeterL) m_masterMeterL->setValue(qBound(0, static_cast<int>(l * 100.0f), 100));
            if (m_masterMeterR) m_masterMeterR->setValue(qBound(0, static_cast<int>(r * 100.0f), 100));
        });
        connect(m_mixxx, &MixxxIntegration::errorOccurred, this, [this](const QString& msg) {
            emit statusMessage(msg);
        });
        connect(m_mixxx, &MixxxIntegration::recordingStopped, this, [this]() {
            if (m_recordButton) m_recordButton->setChecked(false);
        });
        // A widget may be created after the engine has already loaded tracks.
        for (int deck = 1; deck <= 4; ++deck) {
            if (!m_mixxx->isDeckLoaded(deck)) continue;
            auto* widget = m_deckWidgets[deck - 1];
            widget->setTrackInfo(m_mixxx->trackPath(deck));
            widget->setWaveformPeaks(m_mixxx->waveformPeaks(deck));
            widget->setBpm(m_mixxx->estimatedBpm(deck) * m_mixxx->rate(deck));
            widget->setRate(m_mixxx->rate(deck));
            widget->setPosition(m_mixxx->position(deck));
            widget->setPlaying(m_mixxx->isPlaying(deck));
        }
    }
    setActiveDeck(1, true);
}

DjModeWidget::~DjModeWidget() = default;

void DjModeWidget::setAudioEngine(class AudioEngine* engine)
{
    QObject::disconnect(m_streamStopConnection);
    QObject::disconnect(m_modeChangeConnection);
    m_audioEngine = engine;
    if (engine) {
        m_streamStopConnection = connect(engine, &AudioEngine::processingStopped, this, [this]() {
            if (!m_mixxx) return;
            m_mixxx->clearMasterLevels();
            const bool recording = m_mixxx->isRecording();
            bool playing = false;
            for (int deck = 1; deck <= 4; ++deck) playing |= m_mixxx->isPlaying(deck);
            if (!playing && !recording) return;
            // Announce the interruption first so an encoder finalization error
            // raised by stopRecording remains visible rather than being replaced.
            if (playing && recording)
                emit statusMessage(tr("DJ playback paused and mix recording stopped because the audio stream stopped."));
            else if (recording)
                emit statusMessage(tr("DJ mix recording stopped because the audio stream stopped."));
            else
                emit statusMessage(tr("DJ playback paused because the audio stream stopped."));
            pauseAll();
            m_mixxx->stopRecording();
        });
        m_modeChangeConnection = connect(engine, &AudioEngine::modeChanged, this, [this](AudioEngine::Mode) {
            if (m_mixxx) m_mixxx->clearMasterLevels();
        });
        if (!engine->isProcessing() || engine->activeOutputChannels() <= 0 || engine->getMode() != AudioEngine::Mode::DJ) {
            if (m_mixxx) m_mixxx->clearMasterLevels();
        }
    }
    if (m_mainWaveform) m_mainWaveform->setAudioEngine(engine);
    for (int i = 0; i < 4; ++i) {
        if (m_deckWidgets[i]) {
            m_deckWidgets[i]->setAudioEngine(engine);
        }
    }
}

void DjModeWidget::setupUi()
{
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    // Main splitter: Library+Streaming (left) | Decks (center) | Effects (right)
    m_mainSplitter = new QSplitter(Qt::Horizontal);
    mainLayout->addWidget(m_mainSplitter, 1);

    setupLibraryBrowser();
    m_mainSplitter->addWidget(m_libraryArea);

    setupDeckWidgets();
    m_mainSplitter->addWidget(m_deckArea);

    setupEffectsPanel();
    m_mainSplitter->addWidget(m_effectsArea);

    m_mainSplitter->setSizes({280, 960, 280});
    m_mainSplitter->setCollapsible(0, true);
    m_mainSplitter->setCollapsible(2, true);

    setupTransportControls();
    mainLayout->addWidget(m_mixerArea);
}

void DjModeWidget::setupDeckWidgets()
{
    m_deckArea = new QWidget();
    auto* deckLayout = new QVBoxLayout(m_deckArea);
    deckLayout->setContentsMargins(4, 4, 4, 4);
    deckLayout->setSpacing(4);

    // Top: Active deck waveform overview
    m_activeDeckLabel = new QLabel();
    m_activeDeckLabel->setObjectName("activeDeckLabel");
    deckLayout->addWidget(m_activeDeckLabel);
    m_mainWaveform = new WaveformWidget();
    m_mainWaveform->setObjectName("mainDjWaveform");
    m_mainWaveform->setSelectionEnabled(false);
    m_mainWaveform->setMinimumHeight(90);
    m_mainWaveform->setMaximumHeight(130);
    connect(m_mainWaveform, &WaveformWidget::positionClicked, this, [this](double pos) {
        if (m_mixxx) m_mixxx->setPosition(m_lastActiveDeck, pos);
    });
    deckLayout->addWidget(m_mainWaveform);

    // 4 Decks in horizontal splitter
    m_deckSplitter = new QSplitter(Qt::Horizontal);
    deckLayout->addWidget(m_deckSplitter, 1);

    for (int i = 0; i < 4; ++i) {
        m_deckWidgets[i] = new DeckWidget(i + 1, m_mixxx);
        m_deckSplitter->addWidget(m_deckWidgets[i]);

        connect(m_deckWidgets[i], &DeckWidget::activationRequested, this, [this, i]() {
            setActiveDeck(i + 1);
        });
        connect(m_deckWidgets[i], &DeckWidget::playRequested, this, [this, i](bool play) {
            setActiveDeck(i + 1);
            if (m_mixxx) {
                if (!play) m_mixxx->pause(i + 1);
                else if (audioOutputAvailable()) m_mixxx->play(i + 1);
            }
            m_deckWidgets[i]->setPlaying(m_mixxx && m_mixxx->isPlaying(i + 1));
        });
        connect(m_deckWidgets[i], &DeckWidget::cueRequested, this, [this, i](bool cue) {
            if (m_mixxx) m_mixxx->setCue(i + 1, cue);
        });
        connect(m_deckWidgets[i], &DeckWidget::syncRequested, this, [this, i]() {
            if (m_mixxx) {
                m_mixxx->syncDeck(i + 1);
            }
        });
        connect(m_deckWidgets[i], &DeckWidget::volumeChanged, this, [this, i](float vol) {
            if (m_mixxx) m_mixxx->setVolume(i + 1, vol);
        });
        connect(m_deckWidgets[i], &DeckWidget::pitchChanged, this, [this, i](double pitch) {
            if (m_mixxx) {
                m_mixxx->setRate(i + 1, pitch);
            }
        });
        connect(m_deckWidgets[i], &DeckWidget::eqChanged, this, [this, i](float h, float m, float l) {
            if (m_mixxx) m_mixxx->setEq(i + 1, h, m, l);
        });
        connect(m_deckWidgets[i], &DeckWidget::filterChanged, this, [this, i](float freq, float res) {
            if (m_mixxx) m_mixxx->setFilter(i + 1, freq, res);
        });
        connect(m_deckWidgets[i], &DeckWidget::hotcueTriggered, this, [this, i](int cue) {
            if (m_mixxx) m_mixxx->triggerHotcue(i + 1, cue);
        });
        connect(m_deckWidgets[i], &DeckWidget::trackLoadRequested, this, [this, i](const QString& path) {
            if (m_mixxx) m_mixxx->loadTrack(i + 1, path);
        });
    }

    m_deckSplitter->setSizes({240, 240, 240, 240});
    m_deckSplitter->setChildrenCollapsible(false);
}

void DjModeWidget::setupLibraryBrowser()
{
    m_libraryArea = new QWidget();
    auto* layout = new QVBoxLayout(m_libraryArea);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    auto* tabs = new QTabWidget(m_libraryArea);

    m_libraryBrowser = new LibraryBrowser(m_mixxx, tabs);
    connect(m_libraryBrowser, &LibraryBrowser::trackDoubleClicked, this, [this](const QString& path) {
        if (m_mixxx) {
            m_mixxx->loadTrack(m_nextAutoDeck, path);
            m_nextAutoDeck = (m_nextAutoDeck % 4) + 1;
        }
    });
    connect(m_libraryBrowser, &LibraryBrowser::addToDeckRequested, this, [this](int deck, const QString& path) {
        if (m_mixxx && !path.isEmpty()) {
            m_mixxx->loadTrack(deck, path);
        }
    });
    tabs->addTab(m_libraryBrowser, tr("Local Library"));

    m_streamingBrowser = new StreamingBrowser(m_mixxx, tabs);
    connect(m_streamingBrowser, &StreamingBrowser::openStreamingSettingsRequested,
            this, &DjModeWidget::openStreamingSettingsRequested);
    connect(m_streamingBrowser, &StreamingBrowser::statusMessage,
            this, &DjModeWidget::statusMessage);
    tabs->addTab(m_streamingBrowser, tr("Streaming"));

    layout->addWidget(tabs, 1);
}

void DjModeWidget::setupEffectsPanel()
{
    m_effectsArea = new QWidget();
    auto* layout = new QVBoxLayout(m_effectsArea);
    layout->setContentsMargins(4, 4, 4, 4);

    QLabel* label = new QLabel(tr("Effects Rack"));
    label->setStyleSheet("font-weight: bold; font-size: 14px;");
    layout->addWidget(label);

    m_effectsPanel = new EffectsPanel(m_mixxx);
    layout->addWidget(m_effectsPanel, 1);
}

void DjModeWidget::setupTransportControls()
{
    m_mixerArea = new QWidget();
    m_mixerArea->setFixedHeight(96);
    m_mixerArea->setStyleSheet("background-color: #1e1e1e; border-top: 1px solid #333;");

    auto* layout = new QHBoxLayout(m_mixerArea);
    layout->setContentsMargins(12, 4, 12, 4);
    layout->setSpacing(16);

    // Crossfader
    auto* cfLayout = new QVBoxLayout();
    auto* cfHeader = new QLabel(tr("CROSSFADER (A: 1/3  |  B: 2/4)"), this);
    cfHeader->setStyleSheet("color: #ccc; font-size: 11px;");
    cfLayout->addWidget(cfHeader, 0, Qt::AlignHCenter);
    m_crossfader = new QSlider(Qt::Horizontal);
    m_crossfader->setRange(-100, 100);
    m_crossfader->setValue(0);
    m_crossfader->setFixedWidth(240);
    connect(m_crossfader, &QSlider::valueChanged, this, [this](int v) {
        if (m_mixxx) m_mixxx->setCrossfader(v / 100.0f);
    });
    cfLayout->addWidget(m_crossfader, 0, Qt::AlignHCenter);
    layout->addLayout(cfLayout);

    layout->addStretch();

    // Master meters
    auto* meterLayout = new QVBoxLayout();
    meterLayout->addWidget(new QLabel(tr("MASTER OUT"), this), 0, Qt::AlignHCenter);
    m_masterMeterL = new QProgressBar(this);
    m_masterMeterL->setObjectName("djMasterMeterLeft");
    m_masterMeterL->setRange(0, 100);
    m_masterMeterL->setValue(0);
    m_masterMeterL->setTextVisible(false);
    m_masterMeterL->setFixedSize(160, 10);
    m_masterMeterL->setStyleSheet("QProgressBar { border: 1px solid #333; background: #111; } QProgressBar::chunk { background: #00cc44; }");
    m_masterMeterR = new QProgressBar(this);
    m_masterMeterR->setObjectName("djMasterMeterRight");
    m_masterMeterR->setRange(0, 100);
    m_masterMeterR->setValue(0);
    m_masterMeterR->setTextVisible(false);
    m_masterMeterR->setFixedSize(160, 10);
    m_masterMeterR->setStyleSheet("QProgressBar { border: 1px solid #333; background: #111; } QProgressBar::chunk { background: #00cc44; }");
    meterLayout->addWidget(m_masterMeterL);
    meterLayout->addWidget(m_masterMeterR);
    layout->addLayout(meterLayout);

    // Master volume
    auto* masterLayout = new QVBoxLayout();
    masterLayout->addWidget(new QLabel(tr("MASTER"), this), 0, Qt::AlignHCenter);
    m_masterVolume = new QSlider(Qt::Horizontal);
    m_masterVolume->setRange(0, 120);
    m_masterVolume->setValue(85);
    m_masterVolume->setFixedWidth(120);
    connect(m_masterVolume, &QSlider::valueChanged, this, [this](int v) {
        if (m_mixxx) m_mixxx->setMasterVolume(v / 100.0f);
    });
    masterLayout->addWidget(m_masterVolume, 0, Qt::AlignHCenter);
    layout->addLayout(masterLayout);

    // Record / Broadcast buttons
    auto* btnLayout = new QVBoxLayout();
    m_recordButton = new QPushButton(tr("● REC MIX"));
    m_recordButton->setObjectName("djRecordMix");
    m_recordButton->setCheckable(true);
    m_recordButton->setStyleSheet("QPushButton { background: #2a2a2a; color: #fff; border: 1px solid #444; padding: 6px 14px; border-radius: 4px; }"
                                  "QPushButton:checked { background: #cc0000; color: #fff; }");
    connect(m_recordButton, &QPushButton::clicked, this, &DjModeWidget::onRecordButtonClicked);
    btnLayout->addWidget(m_recordButton);

    m_broadcastButton = new QPushButton(tr("LIVE STREAM"));
    m_broadcastButton->setEnabled(false);
    m_broadcastButton->setToolTip(tr("Live broadcasting is not supported yet."));
    btnLayout->addWidget(m_broadcastButton);
    layout->addLayout(btnLayout);
}

bool DjModeWidget::audioOutputAvailable()
{
    if (!m_audioEngine || (m_audioEngine->isProcessing() && m_audioEngine->activeOutputChannels() > 0)) return true;
    emit statusMessage(tr("Cannot play or record a DJ mix: no active audio output stream."));
    return false;
}

void DjModeWidget::playOrPauseActive()
{
    if (!m_mixxx) return;
    if (m_mixxx->isPlaying(m_lastActiveDeck)) m_mixxx->pause(m_lastActiveDeck);
    else if (audioOutputAvailable()) m_mixxx->play(m_lastActiveDeck);
}

void DjModeWidget::pauseAll()
{
    if (!m_mixxx) return;
    for (int d = 1; d <= 4; ++d) m_mixxx->pause(d);
}

void DjModeWidget::stopAll()
{
    if (!m_mixxx) return;
    for (int d = 1; d <= 4; ++d) m_mixxx->stop(d);
}

void DjModeWidget::stopMixRecording()
{
    if (m_mixxx) m_mixxx->stopRecording();
}

void DjModeWidget::toggleRecordMix()
{
    if (m_recordButton) {
        m_recordButton->click();
    }
}

void DjModeWidget::loadTrackDialog(int deck)
{
    QString file = QFileDialog::getOpenFileName(this, tr("Load Track"),
        QStandardPaths::writableLocation(QStandardPaths::MusicLocation),
        tr("Audio Files (*.mp3 *.wav *.flac *.ogg *.opus *.m4a *.aac *.aiff);;All Files (*)"));
    if (!file.isEmpty() && m_mixxx) {
        m_mixxx->loadTrack(deck, file);
    }
}

void DjModeWidget::setActiveDeck(int deck, bool refresh)
{
    if (deck < 1 || deck > 4) return;
    if (deck == m_lastActiveDeck && !refresh) {
        // Restore the checked state if the selected button was clicked again.
        if (m_deckWidgets[deck - 1]) m_deckWidgets[deck - 1]->setActive(true);
        return;
    }
    m_lastActiveDeck = deck;
    for (int i = 0; i < 4; ++i)
        if (m_deckWidgets[i]) m_deckWidgets[i]->setActive(i + 1 == deck);
    if (m_activeDeckLabel) m_activeDeckLabel->setText(tr("Active deck: %1").arg(deck));
    if (m_mainWaveform) {
        // Zoom and selection belong to the old track, not the new one.
        m_mainWaveform->clear();
        if (m_mixxx && m_mixxx->isDeckLoaded(deck)) {
            m_mainWaveform->setWaveformData(m_mixxx->waveformPeaks(deck));
            m_mainWaveform->setPlayheadPosition(m_mixxx->position(deck));
        }
    }
}

void DjModeWidget::onMixxxDeckLoaded(int deck, const QString& path)
{
    if (deck >= 1 && deck <= 4 && m_deckWidgets[deck - 1]) {
        m_deckWidgets[deck - 1]->setTrackInfo(path);
        if (m_mixxx) {
            m_deckWidgets[deck - 1]->setWaveformPeaks(m_mixxx->waveformPeaks(deck));
            m_deckWidgets[deck - 1]->setBpm(m_mixxx->estimatedBpm(deck) * m_mixxx->rate(deck));
            m_deckWidgets[deck - 1]->setRate(m_mixxx->rate(deck));
        }
        setActiveDeck(deck, true);
    }
    emit trackLoaded(deck, path);
}

void DjModeWidget::onMixxxDeckPlayingChanged(int deck, bool playing)
{
    if (deck >= 1 && deck <= 4 && m_deckWidgets[deck - 1]) {
        m_deckWidgets[deck - 1]->setPlaying(playing);
    }
}

void DjModeWidget::onMixxxDeckPositionChanged(int deck, double position)
{
    if (deck >= 1 && deck <= 4 && m_deckWidgets[deck - 1]) {
        m_deckWidgets[deck - 1]->setPosition(position);
        if (deck == m_lastActiveDeck && m_mainWaveform) {
            m_mainWaveform->setPlayheadPosition(position);
        }
    }
}

void DjModeWidget::onMixxxCrossfaderChanged(float value)
{
    if (m_crossfader) {
        m_crossfader->blockSignals(true);
        m_crossfader->setValue(int(value * 100));
        m_crossfader->blockSignals(false);
    }
}

void DjModeWidget::onRecordButtonClicked()
{
    if (!m_mixxx)
        return;

    if (m_recordButton->isChecked()) {
        if (!audioOutputAvailable()) {
            m_recordButton->setChecked(false);
            return;
        }
        QString file = QFileDialog::getSaveFileName(this, tr("Save DJ Mix Recording"),
            QStandardPaths::writableLocation(QStandardPaths::MusicLocation) + "/dj_mix.wav",
            tr("WAV (*.wav);;FLAC (*.flac);;MP3 (*.mp3);;OGG (*.ogg)"));
        if (!file.isEmpty()) {
            if (!audioOutputAvailable() || !m_mixxx->startRecording(file)) {
                m_recordButton->blockSignals(true);
                m_recordButton->setChecked(false);
                m_recordButton->blockSignals(false);
            }
        } else {
            m_recordButton->blockSignals(true);
            m_recordButton->setChecked(false);
            m_recordButton->blockSignals(false);
        }
    } else {
        m_mixxx->stopRecording();
    }
}
