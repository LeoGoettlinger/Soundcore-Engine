#pragma once

#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QProgressBar>
#include <QFrame>
#include <QFileInfo>

class MixxxIntegration;

class DeckWidget : public QWidget
{
    Q_OBJECT
public:
    explicit DeckWidget(int deckNumber, MixxxIntegration* mixxx, QWidget* parent = nullptr);
    ~DeckWidget() override;

    void setAudioEngine(class AudioEngine* engine);
    void setTrackInfo(const QString& path);
    void setWaveformPeaks(const QVector<float>& peaks);
    void setPlaying(bool playing);
    void setActive(bool active);
    void setPosition(double position); // 0.0 - 1.0
    void setBpm(double bpm);
    void setRate(double rate);
    void setKey(const QString& key);

signals:
    void activationRequested();
    void playRequested(bool play);
    void cueRequested(bool cue);
    void syncRequested();
    void volumeChanged(float volume);
    void pitchChanged(double pitch);
    void eqChanged(float high, float mid, float low);
    void filterChanged(float freq, float resonance);
    void hotcueTriggered(int cueNumber);
    void trackLoadRequested(const QString& path);

private slots:
    void onPlayClicked();
    void onCueClicked();
    void onSyncClicked();
    void onHotcueClicked(int cue);
    void onVolumeChanged(int value);
    void onPitchChanged(int value);
    void onEqChanged();
    void onFilterChanged(int value);

private:
    void setupUi();
    void updatePlayButton();

    int m_deckNumber;
    MixxxIntegration* m_mixxx;
    class AudioEngine* m_audioEngine = nullptr;

    // Track info
    QLabel* m_trackLabel = nullptr;
    QLabel* m_timeLabel = nullptr;
    QLabel* m_bpmLabel = nullptr;
    QLabel* m_keyLabel = nullptr;
    double m_durationSeconds = 0.0;

    // Waveform
    class WaveformWidget* m_waveform = nullptr;

    // Transport
    QPushButton* m_activeButton = nullptr;
    QPushButton* m_playButton = nullptr;
    QPushButton* m_cueButton = nullptr;
    QPushButton* m_syncButton = nullptr;
    QPushButton* m_loopButton = nullptr;
    QPushButton* m_hotcueButtons[8] = {nullptr};

    // Controls
    QSlider* m_pitchSlider = nullptr;
    QLabel* m_pitchLabel = nullptr;
    QSlider* m_volumeSlider = nullptr;

    // EQ
    QSlider* m_eqHigh = nullptr;
    QSlider* m_eqMid = nullptr;
    QSlider* m_eqLow = nullptr;

    // Filter
    QSlider* m_filterFreq = nullptr;
    QSlider* m_filterRes = nullptr;
    QLabel* m_filterLabel = nullptr;

    bool m_playing = false;
    bool m_cue = false;
};