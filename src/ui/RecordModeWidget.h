#pragma once

#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QTableView>
#include <QStandardItemModel>
#include <QPushButton>
#include <QSlider>
#include <QLabel>
#include <QComboBox>
#include <QProgressBar>
#include <QToolBar>
#include <QTimer>

class AudacityIntegration;
class WaveformWidget;
class TrackHeaderWidget;
class EffectsRackWidget;

class RecordModeWidget : public QWidget
{
    Q_OBJECT
public:
    explicit RecordModeWidget(AudacityIntegration* audacity, QWidget* parent = nullptr);
    ~RecordModeWidget() override;

    void setAudioEngine(class AudioEngine* engine);

    // Public project/transport actions (shared with MainWindow)
    void newProject();
    void openProjectDialog();
    bool saveProjectDialog(bool saveAs = false);
    bool confirmProjectChange();
    void importAudioDialog();
    void exportAudioDialog();
    void togglePlay();
    void pausePlayback();
    void stopTransport();
    void toggleRecord();

signals:
    void recordingStarted();
    void recordingStopped();
    void exportRequested(const QString& format);
    void statusMessage(const QString& message);

private slots:
    void onRecordClicked();
    void onPlayClicked();
    void onStopClicked();
    void onTrackArmChanged(int track, bool armed);
    void onTrackMuteChanged(int track, bool muted);
    void onTrackSoloChanged(int track, bool solo);
    void onMonitorModeChanged(int track, int mode);
    void updateLevelMeters();
    void refreshSelectedTrackWaveform();

private:
    bool saveProjectDialogImpl(bool saveAs, bool stopCaptureBeforeSave);
    void setupUi();
    void setupTimeline();
    void setupTrackHeaders();
    void setupMixer();
    void setupTransport();
    void createTrack(int trackCount = 14);
    void refreshTrackState();

    AudacityIntegration* m_audacity = nullptr;
    class AudioEngine* m_audioEngine = nullptr;
    QMetaObject::Connection m_streamStopConnection;
    QMetaObject::Connection m_modeChangeConnection;

    QWidget* m_timelineArea = nullptr;
    WaveformWidget* m_mainWaveform = nullptr;
    QTableView* m_trackView = nullptr;
    QStandardItemModel* m_trackModel = nullptr;
    TrackHeaderWidget* m_trackHeader = nullptr;
    EffectsRackWidget* m_effectsRack = nullptr;

    QWidget* m_mixerArea = nullptr;
    QVector<QWidget*> m_trackStrips;
    QVector<QLabel*> m_trackNames;
    QVector<QSlider*> m_trackFaders;
    QVector<QProgressBar*> m_trackMeters;
    QVector<QPushButton*> m_trackMutes;
    QVector<QPushButton*> m_trackSolos;
    QVector<QPushButton*> m_trackArms;
    QVector<QComboBox*> m_trackMonitors;
    QVector<QComboBox*> m_trackInputs;

    QWidget* m_transportBar = nullptr;
    QPushButton* m_playButton = nullptr;
    QPushButton* m_recordButton = nullptr;
    QPushButton* m_stopButton = nullptr;
    QLabel* m_timeLabel = nullptr;
    QSlider* m_masterFader = nullptr;
    QProgressBar* m_masterMeterL = nullptr;
    QProgressBar* m_masterMeterR = nullptr;

    bool m_playing = false;
    bool m_recording = false;
    int m_trackCount = 14;
    int m_selectedTrack = 0;
    QTimer* m_meterTimer = nullptr;
};
