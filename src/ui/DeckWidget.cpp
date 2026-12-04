#include "DeckWidget.h"
#include "WaveformWidget.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QStyle>
#include <QDebug>

DeckWidget::DeckWidget(int deckNumber, MixxxIntegration* mixxx, QWidget* parent)
    : QWidget(parent), m_deckNumber(deckNumber), m_mixxx(mixxx)
{
    setupUi();
    setMinimumWidth(280);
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
    QString name = QFileInfo(path).baseName();
    if (m_trackLabel) m_trackLabel->setText(name);
}

void DeckWidget::setPlaying(bool playing)
{
    m_playing = playing;
    updatePlayButton();
}

void DeckWidget::setPosition(double position)
{
    if (m_waveform) m_waveform->setPlayheadPosition(position);
}

void DeckWidget::setBpm(double bpm)
{
    if (m_bpmLabel) m_bpmLabel->setText(QString("BPM: %1").arg(bpm, 0, 'f', 1));
}

void DeckWidget::setKey(const QString& key)
{
    if (m_keyLabel) m_keyLabel->setText(QString("Key: %1").arg(key));
}

void DeckWidget::setupUi()
{
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(4, 4, 4, 4);
    mainLayout->setSpacing(4);

    // Deck header
    auto* headerLayout = new QHBoxLayout();
    m_trackLabel = new QLabel(QString("Deck %1").arg(m_deckNumber));
    m_trackLabel->setStyleSheet("font-weight: bold; font-size: 14px;");
    headerLayout->addWidget(m_trackLabel);
    headerLayout->addStretch();

    m_bpmLabel = new QLabel("BPM: --");
    m_bpmLabel->setStyleSheet("color: #888; font-size: 11px;");
    headerLayout->addWidget(m_bpmLabel);

    m_keyLabel = new QLabel("Key: --");
    m_keyLabel->setStyleSheet("color: #888; font-size: 11px;");
    headerLayout->addWidget(m_keyLabel);

    mainLayout->addLayout(headerLayout);

    // Waveform
    m_waveform = new WaveformWidget();
    m_waveform->setMinimumHeight(100);
    m_waveform->setFrameStyle(QFrame::Box | QFrame::Sunken);
    m_waveform->setStyleSheet("background: #1a1a1a; border: 1px solid #333;");
    mainLayout->addWidget(m_waveform, 1);

    // Transport controls
    auto* transportLayout = new QHBoxLayout();
    transportLayout->setSpacing(4);

    m_playButton = new QPushButton();
    m_playButton->setIcon(style()->standardIcon(QStyle::SP_MediaPlay));
    m_playButton->setFixedSize(40, 40);
    m_playButton->setCheckable(true);
    connect(m_playButton, &QPushButton::clicked, this, &DeckWidget::onPlayClicked);
    transportLayout->addWidget(m_playButton);

    m_cueButton = new QPushButton("CUE");
    m_cueButton->setFixedSize(50, 40);
    m_cueButton->setCheckable(true);
    m_cueButton->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 3px; }"
                               "QPushButton:checked { background: #ffaa00; color: #000; }");
    connect(m_cueButton, &QPushButton::clicked, this, &DeckWidget::onCueClicked);
    transportLayout->addWidget(m_cueButton);

    m_syncButton = new QPushButton("SYNC");
    m_syncButton->setFixedSize(50, 40);
    m_syncButton->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 3px; }"
                                "QPushButton:pressed { background: #0088ff; }");
    connect(m_syncButton, &QPushButton::clicked, this, &DeckWidget::onSyncClicked);
    transportLayout->addWidget(m_syncButton);

    transportLayout->addStretch();

    // Hotcues
    for (int i = 0; i < 8; ++i) {
        m_hotcueButtons[i] = new QPushButton(QString::number(i + 1));
        m_hotcueButtons[i]->setFixedSize(32, 32);
        m_hotcueButtons[i]->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 3px; font-size: 10px; }"
                                          "QPushButton:pressed { background: #ff6600; }");
        int cueNum = i + 1;
        connect(m_hotcueButtons[i], &QPushButton::clicked, this, [this, cueNum]() {
            emit hotcueTriggered(cueNum);
        });
        transportLayout->addWidget(m_hotcueButtons[i]);
    }

    mainLayout->addLayout(transportLayout);

    // Pitch fader
    auto* pitchLayout = new QHBoxLayout();
    m_pitchLabel = new QLabel("+0.00%");
    m_pitchLabel->setFixedWidth(60);
    m_pitchLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    pitchLayout->addWidget(m_pitchLabel);

    m_pitchSlider = new QSlider(Qt::Vertical);
    m_pitchSlider->setRange(-100, 100); // -100% to +100% -> 0.5x to 2.0x
    m_pitchSlider->setValue(0);
    m_pitchSlider->setInvertedAppearance(true);
    m_pitchSlider->setFixedHeight(120);
    m_pitchSlider->setTickPosition(QSlider::TicksBothSides);
    m_pitchSlider->setTickInterval(25);
    connect(m_pitchSlider, &QSlider::valueChanged, this, &DeckWidget::onPitchChanged);
    pitchLayout->addWidget(m_pitchSlider);
    mainLayout->addLayout(pitchLayout);

    // Volume fader
    auto* volLayout = new QHBoxLayout();
    QLabel* volLabel = new QLabel("VOL");
    volLabel->setFixedWidth(30);
    volLayout->addWidget(volLabel);

    m_volumeSlider = new QSlider(Qt::Vertical);
    m_volumeSlider->setRange(0, 100);
    m_volumeSlider->setValue(80);
    m_volumeSlider->setInvertedAppearance(true);
    m_volumeSlider->setFixedHeight(120);
    connect(m_volumeSlider, &QSlider::valueChanged, this, &DeckWidget::onVolumeChanged);
    volLayout->addWidget(m_volumeSlider);
    mainLayout->addLayout(volLayout);

    // EQ section
    auto* eqLayout = new QHBoxLayout();
    eqLayout->setSpacing(8);

    auto createEqSlider = [this, &eqLayout](const char* label, QSlider*& slider) {
        auto* vLayout = new QVBoxLayout();
        QLabel* lbl = new QLabel(label);
        lbl->setAlignment(Qt::AlignHCenter);
        lbl->setStyleSheet("font-size: 10px; color: #888;");
        vLayout->addWidget(lbl);

        slider = new QSlider(Qt::Vertical);
        slider->setRange(0, 200); // 0.0 to 2.0
        slider->setValue(100);    // 1.0 (flat)
        slider->setInvertedAppearance(true);
        slider->setFixedHeight(80);
        slider->setTickPosition(QSlider::TicksBothSides);
        slider->setTickInterval(50);
        connect(slider, &QSlider::valueChanged, this, &DeckWidget::onEqChanged);
        vLayout->addWidget(slider);
        eqLayout->addLayout(vLayout);
    };

    createEqSlider("HI", m_eqHigh);
    createEqSlider("MID", m_eqMid);
    createEqSlider("LOW", m_eqLow);

    mainLayout->addLayout(eqLayout);

    // Filter
    auto* filterLayout = new QHBoxLayout();
    m_filterLabel = new QLabel("FILTER: OFF");
    m_filterLabel->setAlignment(Qt::AlignHCenter);
    m_filterLabel->setStyleSheet("font-size: 10px; color: #888;");
    filterLayout->addWidget(m_filterLabel);

    m_filterFreq = new QSlider(Qt::Horizontal);
    m_filterFreq->setRange(20, 20000);
    m_filterFreq->setValue(1000);
    m_filterFreq->setStyleSheet("QSlider::handle { background: #ff6600; }");
    connect(m_filterFreq, &QSlider::valueChanged, this, &DeckWidget::onFilterChanged);
    filterLayout->addWidget(m_filterFreq);

    m_filterRes = new QSlider(Qt::Horizontal);
    m_filterRes->setRange(0, 100);
    m_filterRes->setValue(0);
    m_filterRes->setMaximumWidth(80);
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
    bool play = m_playButton->isChecked();
    emit playRequested(play);
}

void DeckWidget::onCueClicked()
{
    bool cue = m_cueButton->isChecked();
    m_cue = cue;
    emit cueRequested(cue);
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
    // Convert -100..100 to 0.5x..2.0x
    double pitch = 1.0 + (value / 100.0);
    m_pitchLabel->setText(QString("%1%2%").arg(value >= 0 ? "+" : "").arg(value));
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
    float freq = m_filterFreq->value();
    float res = m_filterRes->value() / 100.0f;
    m_filterLabel->setText(QString("FILTER: %1Hz Q%2").arg(freq).arg(res, 0, 'f', 1));
    emit filterChanged(freq, res);
}