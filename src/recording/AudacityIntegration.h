#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QMap>
#include <QVariant>
#include <memory>

class AudacityIntegration : public QObject
{
    Q_OBJECT
public:
    explicit AudacityIntegration(QObject* parent = nullptr);
    ~AudacityIntegration() override;

    bool initialize();
    void shutdown();

    // Project management
    bool createProject(int sampleRate = 48000, int channels = 2);
    bool openProject(const QString& filePath);
    bool saveProject(const QString& filePath = QString());
    QString currentProjectPath() const;
    bool isProjectModified() const;
    int projectSampleRate() const;

    // Track management
    int trackCount() const;
    bool addTrack(int channels = 1); // 1=mono, 2=stereo
    bool removeTrack(int trackIndex);
    void setTrackName(int trackIndex, const QString& name);
    QString trackName(int trackIndex) const;
    void setTrackInputChannel(int trackIndex, int inputChannel);
    int trackInputChannel(int trackIndex) const;

    // Recording
    bool startRecording();
    void stopRecording();
    void pauseRecording();
    bool isRecording() const;
    void setTrackArmed(int trackIndex, bool armed);
    bool isTrackArmed(int trackIndex) const;

    // Playback
    void play();
    void pause();
    void stop();
    void setPosition(double position); // 0.0 - 1.0
    double position() const;
    double duration() const;
    bool isPlaying() const;

    // Track controls
    void setTrackMute(int trackIndex, bool muted);
    bool isTrackMuted(int trackIndex) const;
    void setTrackSolo(int trackIndex, bool solo);
    bool isTrackSolo(int trackIndex) const;
    // Off: no input; Auto: armed inputs during transport when not playing a
    // clip; On: live input even while stopped and alongside playback.
    void setTrackMonitor(int trackIndex, int mode);
    int trackMonitor(int trackIndex) const;
    void setTrackVolume(int trackIndex, float volume); // 0.0 - 2.0
    float trackVolume(int trackIndex) const;
    void setTrackPan(int trackIndex, float pan); // -1.0 (L) to 1.0 (R)
    float trackPan(int trackIndex) const;
    float trackLevel(int trackIndex) const;

    // Master
    void setMasterVolume(float volume);
    float masterVolume() const;

    // Audio data
    bool importAudio(int trackIndex, const QString& filePath, double positionSeconds = 0.0);
    QVector<float> getWaveformData(int trackIndex, int startSample, int numSamples);
    QVector<float> getWaveformPeaks(int trackIndex, int numPeaks);

    // Editing
    void cut();
    void copy();
    void paste();
    void deleteSelection();
    void splitClip(int trackIndex, double position);
    void joinClips(int trackIndex);
    void setSelectedTrack(int trackIndex);
    void setSelection(double start, double end);
    void setSelection(int trackIndex, double start, double end);
    bool undo();
    bool redo();
    bool canUndo() const;
    bool canRedo() const;

    // Effects
    QStringList availableEffects() const;
    bool applyEffect(int trackIndex, const QString& effectName, const QMap<QString, QVariant>& parameters = {});
    bool applyEffectToSelection(const QString& effectName, const QMap<QString, QVariant>& parameters = {});

    // Export
    bool exportAudio(const QString& filePath, const QString& format, int sampleRate = -1, int bitDepth = -1);
    QStringList supportedExportFormats() const;

    // Mixcast 4 specific
    void setupMixcastRecording(); // Creates 14 tracks with correct input mapping

    // Called after a stream/mode interruption to clear live-monitor meters.
    void clearLiveMonitorMeters();

    // Real-time DSP callback (also public for unit tests)
    void processAudio(const float* input, int inChannels, float* output, int outChannels, int frames, double sampleRate);

signals:
    void projectCreated(const QString& path);
    void projectOpened(const QString& path);
    void projectSaved(const QString& path);
    void recordingStarted();
    void recordingStopped();
    void recordingPaused();
    void playbackStarted();
    void playbackStopped();
    void positionChanged(double position);
    void trackAdded(int index);
    void trackRemoved(int index);
    void tracksRestored(); // Undo/redo may restore both structure and controls.
    void trackWaveformChanged(int index);
    void trackArmedChanged(int track, bool armed);
    void trackMuteChanged(int track, bool muted);
    void trackSoloChanged(int track, bool solo);
    void levelMeterUpdate(int track, float level);
    void masterLevelsChanged(float left, float right);
    void errorOccurred(const QString& message);

private:
    void processAudioInternal(const float* input, int inChannels, float* output, int outChannels,
                              int frames, double sampleRate, bool checkMode);
    bool applyEffectInternal(int trackIndex, bool selection, const QString& effectName,
                             const QMap<QString, QVariant>& parameters);
    struct Impl;
    std::unique_ptr<Impl> pimpl;
};
