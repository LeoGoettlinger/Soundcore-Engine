#include "DeckWidget.h"
#include "MixxxIntegration.h"
#include "WaveformWidget.h"
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStyle>
#include <QVBoxLayout>
#include <QDebug>
#include <cmath>

DeckWidget::DeckWidget(int deckNumber, MixxxIntegration* mixxx, QWidget* parent)
    : QWidget(parent), m_deckNumber(deckNumber), m_mixxx(mixxx)
{
    setObjectName(QString("deckWidget%1").arg(m_deckNumber));
    setupUi();
    setMinimumWidth(220);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

DeckWidget::~DeckWidget() = default;

void DeckWidget::setAudioEngine(class AudioEngine* engine)
{
    m_audioEngine = engine;
    if (m_waveform) m_waveform->setAudioEngine(engine);
}

void DeckWidget::setTrackInfo(const QString& path)
{
    QString name = QFileInfo(path).completeBaseName();
    if (m_trackLabel) {
        m_trackLabel->setText(name.isEmpty() ? QString("Deck %1").arg(m_deckNumber) : name);
        m_trackLabel->setToolTip(path);
    }
    m_durationSeconds = m_mixxx ? m_mixxx->trackDuration(m_deckNumber) : 0.0;
    setPosition(0.0);
    if (m_loopButton) {
        m_loopButton->blockSignals(true);
        m_loopButton->setChecked(false);
        m_loopButton->blockSignals(false);
    }
    for (int i = 0; i < 8; ++i) {
        if (m_hotcueButtons[i]) {
            m_hotcueButtons[i]->setStyleSheet(
                "QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 3px; font-size: 10px; }"
                "QPushButton:pressed { background: #ff6600; }");
        }
    }
}

void DeckWidget::setWaveformPeaks(const QVector<float>& peaks)
{
    if (m_waveform) {
        m_waveform->clear();
        m_waveform->setWaveformData(peaks);
    }
}

void DeckWidget::setActive(bool active)
{
    if (m_activeButton) m_activeButton->setChecked(active);
}

void DeckWidget::setPlaying(bool playing)
{
    m_playing = playing;
    updatePlayButton();
}

void DeckWidget::setPosition(double position)
{
    if (m_waveform) m_waveform->setPlayheadPosition(position);
    if (m_timeLabel) {
        int totalSec = static_cast<int>(m_durationSeconds);
        int curSec = static_cast<int>(position * m_durationSeconds);
        m_timeLabel->setText(QString("%1:%2 / %3:%4")
            .arg(curSec / 60, 2, 10, QChar('0'))
            .arg(curSec % 60, 2, 10, QChar('0'))
            .arg(totalSec / 60, 2, 10, QChar('0'))
            .arg(totalSec % 60, 2, 10, QChar('0')));
    }
}

void DeckWidget::setBpm(double bpm)
{
    if (m_bpmLabel) m_bpmLabel->setText(QString("BPM: %1").arg(bpm, 0, 'f', 1));
}

void DeckWidget::setRate(double rate)
{
    if (!std::isfinite(rate)) return;
    const double percent = (rate - 1.0) * 100.0;
    if (m_pitchSlider) {
        const QSignalBlocker blocker(m_pitchSlider);
        m_pitchSlider->setValue(qRound(percent));
    }
    if (m_pitchLabel)
        m_pitchLabel->setText(QString("%1%2%").arg(percent >= 0 ? "+" : "").arg(percent, 0, 'f', 1));
}

void DeckWidget::setKey(const QString& key)
{
    if (m_keyLabel) m_keyLabel->setText(QString("Key: %1").arg(key));
}

void DeckWidget::setupUi()
{
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(6, 6, 6, 6);
    mainLayout->setSpacing(6);

    // Deck header
    auto* headerLayout = new QHBoxLayout();
    m_activeButton = new QPushButton(QString::number(m_deckNumber));
    m_activeButton->setObjectName("deckSelect");
    m_activeButton->setCheckable(true);
    m_activeButton->setToolTip(tr("Select this deck for the overview and toolbar transport."));
    connect(m_activeButton, &QPushButton::clicked, this, &DeckWidget::activationRequested);
    headerLayout->addWidget(m_activeButton);

    m_trackLabel = new QLabel(QString("Deck %1").arg(m_deckNumber));
    m_trackLabel->setStyleSheet("font-weight: bold; font-size: 13px;");
    m_trackLabel->setMinimumWidth(80);
    headerLayout->addWidget(m_trackLabel, 1);

    m_bpmLabel = new QLabel("BPM: --");
    m_bpmLabel->setStyleSheet("color: #aaa; font-size: 11px;");
    headerLayout->addWidget(m_bpmLabel);

    m_timeLabel = new QLabel("00:00 / 00:00");
    m_timeLabel->setStyleSheet("color: #00ccff; font-size: 11px; font-family: monospace;");
    headerLayout->addWidget(m_timeLabel);

    auto* loadBtn = new QPushButton(tr("Load"), this);
    loadBtn->setFixedHeight(22);
    connect(loadBtn, &QPushButton::clicked, this, [this]() {
        QString file = QFileDialog::getOpenFileName(this,
            tr("Load Track to Deck %1").arg(m_deckNumber),
            QStandardPaths::writableLocation(QStandardPaths::MusicLocation),
            tr("Audio Files (*.mp3 *.wav *.flac *.ogg *.opus *.m4a *.aac *.aiff);;All Files (*)"));
        if (!file.isEmpty()) {
            emit trackLoadRequested(file);
        }
    });
    headerLayout->addWidget(loadBtn);
    mainLayout->addLayout(headerLayout);

    // Waveform
    m_waveform = new WaveformWidget();
    m_waveform->setObjectName("deckWaveform");
    m_waveform->setSelectionEnabled(false);
    m_waveform->setMinimumHeight(80);
    m_waveform->setFrameStyle(QFrame::Box | QFrame::Sunken);
    m_waveform->setStyleSheet("background: #1a1a1a; border: 1px solid #333;");
    connect(m_waveform, &WaveformWidget::positionClicked, this, [this](double pos) {
        emit activationRequested();
        if (m_mixxx) m_mixxx->setPosition(m_deckNumber, pos);
    });
    mainLayout->addWidget(m_waveform, 1);

    // Transport controls
    auto* transportLayout = new QHBoxLayout();
    transportLayout->setSpacing(4);

    m_playButton = new QPushButton();
    m_playButton->setObjectName("deckPlay");
    m_playButton->setIcon(style()->standardIcon(QStyle::SP_MediaPlay));
    m_playButton->setFixedSize(36, 32);
    m_playButton->setCheckable(true);
    connect(m_playButton, &QPushButton::clicked, this, &DeckWidget::onPlayClicked);
    transportLayout->addWidget(m_playButton);

    m_cueButton = new QPushButton("CUE");
    m_cueButton->setObjectName("deckCue");
    m_cueButton->setFixedSize(44, 32);
    m_cueButton->setCheckable(true);
    m_cueButton->setEnabled(false);
    m_cueButton->setToolTip(tr("Separate headphone cue output is not supported yet."));
    m_cueButton->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 3px; }"
                               "QPushButton:checked { background: #ffaa00; color: #000; }");
    connect(m_cueButton, &QPushButton::clicked, this, &DeckWidget::onCueClicked);
    transportLayout->addWidget(m_cueButton);

    m_syncButton = new QPushButton("SYNC");
    m_syncButton->setFixedSize(46, 32);
    m_syncButton->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 3px; }"
                                "QPushButton:pressed { background: #0088ff; }");
    m_syncButton->setToolTip(tr("Match tempo to another playing deck; beat alignment is not supported."));
    connect(m_syncButton, &QPushButton::clicked, this, &DeckWidget::onSyncClicked);
    transportLayout->addWidget(m_syncButton);

    m_loopButton = new QPushButton("LOOP", this);
    m_loopButton->setObjectName("deckLoop");
    m_loopButton->setFixedSize(46, 32);
    m_loopButton->setCheckable(true);
    m_loopButton->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 3px; }"
                                "QPushButton:checked { background: #00aa88; color: #fff; }");
    m_loopButton->setToolTip(tr("Loop the next 4% of the track, up to its end."));
    connect(m_loopButton, &QPushButton::toggled, this, [this](bool on) {
        double pos = m_mixxx ? m_mixxx->position(m_deckNumber) : 0.0;
        double end = std::min(1.0, pos + 0.04);
        if (!m_mixxx || !m_mixxx->setLoop(m_deckNumber, on, pos, end)) {
            const QSignalBlocker blocker(m_loopButton);
            m_loopButton->setChecked(false);
        }
    });
    transportLayout->addWidget(m_loopButton);

    transportLayout->addStretch();
    mainLayout->addLayout(transportLayout);

    // Hotcues (2 rows of 4)
    auto* hotcueGrid = new QGridLayout();
    hotcueGrid->setSpacing(3);
    for (int i = 0; i < 8; ++i) {
        m_hotcueButtons[i] = new QPushButton(QString::number(i + 1));
        m_hotcueButtons[i]->setFixedHeight(24);
        m_hotcueButtons[i]->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 3px; font-size: 10px; }"
                                          "QPushButton:pressed { background: #ff6600; }");
        int cueNum = i + 1;
        connect(m_hotcueButtons[i], &QPushButton::clicked, this, [this, cueNum, i]() {
            if (!m_mixxx || !m_mixxx->isDeckLoaded(m_deckNumber)) return;
            emit hotcueTriggered(cueNum);
            m_hotcueButtons[i]->setStyleSheet("QPushButton { background: #d95f02; border: 1px solid #ff8800; color: #fff; border-radius: 3px; font-size: 10px; }");
        });
        hotcueGrid->addWidget(m_hotcueButtons[i], i / 4, i % 4);
    }
    mainLayout->addLayout(hotcueGrid);

    // Side-by-side Mixer Strips: Pitch | Vol | HI | MID | LOW
    auto* stripsLayout = new QHBoxLayout();
    stripsLayout->setSpacing(6);

    auto addVSlider = [&stripsLayout](const QString& title, QSlider*& slider, int min, int max, int val, QLabel** valLbl = nullptr) {
        auto* col = new QVBoxLayout();
        col->setSpacing(2);
        auto* lbl = new QLabel(title);
        lbl->setAlignment(Qt::AlignHCenter);
        lbl->setStyleSheet("font-size: 10px; color: #aaa;");
        col->addWidget(lbl);

        slider = new QSlider(Qt::Vertical);
        slider->setRange(min, max);
        slider->setValue(val);
        slider->setFixedHeight(95);
        col->addWidget(slider, 0, Qt::AlignHCenter);

        if (valLbl) {
            *valLbl = new QLabel("0%");
            (*valLbl)->setAlignment(Qt::AlignHCenter);
            (*valLbl)->setStyleSheet("font-size: 9px; color: #888;");
            col->addWidget(*valLbl);
        }
        stripsLayout->addLayout(col);
    };

    addVSlider("PITCH", m_pitchSlider, -75, 300, 0, &m_pitchLabel);
    m_pitchSlider->setObjectName("deckPitch");
    m_pitchSlider->setToolTip(tr("Playback speed and pitch change together."));
    setRate(m_mixxx ? m_mixxx->rate(m_deckNumber) : 1.0);
    connect(m_pitchSlider, &QSlider::valueChanged, this, &DeckWidget::onPitchChanged);

    addVSlider("VOL", m_volumeSlider, 0, 100, 80);
    connect(m_volumeSlider, &QSlider::valueChanged, this, &DeckWidget::onVolumeChanged);

    addVSlider("HI", m_eqHigh, 0, 200, 100);
    connect(m_eqHigh, &QSlider::valueChanged, this, &DeckWidget::onEqChanged);

    addVSlider("MID", m_eqMid, 0, 200, 100);
    connect(m_eqMid, &QSlider::valueChanged, this, &DeckWidget::onEqChanged);

    addVSlider("LOW", m_eqLow, 0, 200, 100);
    connect(m_eqLow, &QSlider::valueChanged, this, &DeckWidget::onEqChanged);

    mainLayout->addLayout(stripsLayout);

    // Filter
    auto* filterLayout = new QHBoxLayout();
    m_filterLabel = new QLabel("FILTER");
    m_filterLabel->setStyleSheet("font-size: 10px; color: #aaa;");
    filterLayout->addWidget(m_filterLabel);

    m_filterFreq = new QSlider(Qt::Horizontal);
    m_filterFreq->setRange(20, 20000);
    m_filterFreq->setValue(20000);
    connect(m_filterFreq, &QSlider::valueChanged, this, &DeckWidget::onFilterChanged);
    filterLayout->addWidget(m_filterFreq, 1);

    m_filterRes = new QSlider(Qt::Horizontal);
    m_filterRes->setRange(0, 100);
    m_filterRes->setValue(0);
    m_filterRes->setMaximumWidth(60);
    connect(m_filterRes, &QSlider::valueChanged, this, &DeckWidget::onFilterChanged);
    filterLayout->addWidget(m_filterRes);

    mainLayout->addLayout(filterLayout);
}

void DeckWidget::updatePlayButton()
{
    if (m_playButton) {
        m_playButton->blockSignals(true);
        m_playButton->setIcon(style()->standardIcon(m_playing ? QStyle::SP_MediaPause : QStyle::SP_MediaPlay));
        m_playButton->setChecked(m_playing);
        m_playButton->blockSignals(false);
    }
}

void DeckWidget::onPlayClicked()
{
    emit playRequested(m_playButton->isChecked());
}

void DeckWidget::onCueClicked()
{
    m_cue = m_cueButton->isChecked();
    emit cueRequested(m_cue);
}

void DeckWidget::onSyncClicked()
{
    emit syncRequested();
}

void DeckWidget::onHotcueClicked(int cue)
{
    emit hotcueTriggered(cue);
}

void DeckWidget::onVolumeChanged(int value)
{
    emit volumeChanged(value / 100.0f);
}

void DeckWidget::onPitchChanged(int value)
{
    double pitch = 1.0 + (value / 100.0);
    if (m_pitchLabel) {
        m_pitchLabel->setText(QString("%1%2%").arg(value >= 0 ? "+" : "").arg(value));
    }
    emit pitchChanged(pitch);
}

void DeckWidget::onEqChanged()
{
    float high = m_eqHigh->value() / 100.0f;
    float mid = m_eqMid->value() / 100.0f;
    float low = m_eqLow->value() / 100.0f;
    emit eqChanged(high, mid, low);
}

void DeckWidget::onFilterChanged(int)
{
    float freq = static_cast<float>(m_filterFreq->value());
    float res = m_filterRes->value() / 100.0f;
    m_filterLabel->setText(freq >= 19500.0f && res <= 0.05f
                               ? tr("FILTER: OFF")
                               : QString("FLT %1Hz").arg(static_cast<int>(freq)));
    emit filterChanged(freq, res);
}
