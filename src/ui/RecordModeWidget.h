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
#include <QTabWidget>
#include <QToolBar>
#include <QMenuBar>
#include <QTimer>
#include <QProgressBar>
#include <QApplication>
#include <QFileDialog>
#include <QStandardPaths>
#include <QHeaderView>
#include <QStyle>
#include <QMessageBox>
#include <QDateTime>

class AudacityIntegration;
class WaveformWidget;
class TrackHeaderWidget;
class EffectsRackWidget;
class ExportManager;

class RecordModeWidget : public QWidget
{
    Q_OBJECT
public:
    explicit RecordModeWidget(AudacityIntegration* audacity, QWidget* parent = nullptr);
    ~RecordModeWidget() override;

    void setAudioEngine(class AudioEngine* engine);

signals:
    void recordingStarted();
    void recordingStopped();
    void exportRequested(const QString& format);

private slots:
    void onRecordClicked();
    void onPlayClicked();
    void onStopClicked();
    void onTrackArmChanged(int track, bool armed);
    void onTrackMuteChanged(int track, bool muted);
    void onTrackSoloChanged(int track, bool solo);
    void onMonitorModeChanged(int track, int mode);
    void updateTransportState();
    void updateLevelMeters();

private:
    void setupUi();
    void setupTimeline();
    void setupTrackHeaders();
    void setupMixer();
    void setupTransport();
    void setupMenuBar();
    void createTrack(int trackCount = 14);
    void updateTrackInputs();

    AudacityIntegration* m_audacity = nullptr;
    class AudioEngine* m_audioEngine = nullptr;

    // Timeline
    QWidget* m_timelineArea = nullptr;
    WaveformWidget* m_mainWaveform = nullptr;
    QTableView* m_trackView = nullptr;
    QStandardItemModel* m_trackModel = nullptr;
    TrackHeaderWidget* m_trackHeader = nullptr;

    // Mixer
    QWidget* m_mixerArea = nullptr;
    QVector<QSlider*> m_trackFaders;
    QVector<QPushButton*> m_trackMutes;
    QVector<QPushButton*> m_trackSolos;
    QVector<QPushButton*> m_trackArms;
    QVector<QComboBox*> m_trackMonitors;
    QVector<QComboBox*> m_trackInputs;

    // Transport
    QPushButton* m_playButton = nullptr;
    QPushButton* m_recordButton = nullptr;
    QPushButton* m_stopButton = nullptr;
    QPushButton* m_loopButton = nullptr;
    QLabel* m_timeLabel = nullptr;
    QSlider* m_masterFader = nullptr;

    // Effects
    QWidget* m_effectsArea = nullptr;
    EffectsRackWidget* m_effectsRack = nullptr;

    // Menu/Toolbar
    QMenuBar* m_menuBar = nullptr;
    QToolBar* m_toolBar = nullptr;

    // State
    bool m_playing = false;
    bool m_recording = false;
    int m_trackCount = 14;
    QTimer* m_meterTimer = nullptr;
};