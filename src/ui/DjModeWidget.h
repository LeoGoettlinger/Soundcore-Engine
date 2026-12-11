#pragma once

#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QPushButton>
#include <QSlider>
#include <QLabel>
#include <QProgressBar>
#include <QTabWidget>

class MixxxIntegration;
class WaveformWidget;
class LibraryBrowser;
class StreamingBrowser;
class EffectsPanel;
class DeckWidget;

class DjModeWidget : public QWidget
{
    Q_OBJECT
public:
    explicit DjModeWidget(MixxxIntegration* mixxx, QWidget* parent = nullptr);
    ~DjModeWidget() override;

    void setAudioEngine(class AudioEngine* engine);

    // Transport helpers for MainWindow toolbar
    void playOrPauseActive();
    void pauseAll();
    void stopAll();
    void stopMixRecording();
    void toggleRecordMix();
    void loadTrackDialog(int deck = 1);

signals:
    void trackLoaded(int deck, const QString& path);
    void recordRequested(bool start);
    void openStreamingSettingsRequested();
    void statusMessage(const QString& msg);

private slots:
    void onMixxxDeckLoaded(int deck, const QString& path);
    void onMixxxDeckPlayingChanged(int deck, bool playing);
    void onMixxxDeckPositionChanged(int deck, double position);
    void onMixxxCrossfaderChanged(float value);
    void onRecordButtonClicked();

private:
    bool audioOutputAvailable();
    void setActiveDeck(int deck, bool refresh = false);
    void setupUi();
    void setupDeckWidgets();
    void setupLibraryBrowser();
    void setupEffectsPanel();
    void setupTransportControls();

    MixxxIntegration* m_mixxx = nullptr;
    class AudioEngine* m_audioEngine = nullptr;
    QMetaObject::Connection m_streamStopConnection;
    QMetaObject::Connection m_modeChangeConnection;

    QWidget* m_deckArea = nullptr;
    QWidget* m_mixerArea = nullptr;
    QWidget* m_libraryArea = nullptr;
    QWidget* m_effectsArea = nullptr;
    QSplitter* m_mainSplitter = nullptr;
    QSplitter* m_deckSplitter = nullptr;

    DeckWidget* m_deckWidgets[4] = {nullptr, nullptr, nullptr, nullptr};
    LibraryBrowser* m_libraryBrowser = nullptr;
    StreamingBrowser* m_streamingBrowser = nullptr;
    EffectsPanel* m_effectsPanel = nullptr;
    WaveformWidget* m_mainWaveform = nullptr;
    QLabel* m_activeDeckLabel = nullptr;

    QSlider* m_crossfader = nullptr;
    QSlider* m_masterVolume = nullptr;
    QProgressBar* m_masterMeterL = nullptr;
    QProgressBar* m_masterMeterR = nullptr;
    QPushButton* m_recordButton = nullptr;
    QPushButton* m_broadcastButton = nullptr;

    int m_nextAutoDeck = 1;
    int m_lastActiveDeck = 1;
};
