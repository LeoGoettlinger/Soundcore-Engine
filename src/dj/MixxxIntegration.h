#pragma once

#include <QObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>
#include <memory>

class MixxxIntegration : public QObject
{
    Q_OBJECT
public:
    struct LibraryTrack {
        QString filePath;
        QString title;
        QString artist;
        QString album;
        double durationSeconds = 0.0;
        double bpm = 120.0;
        QString key;
    };

    explicit MixxxIntegration(QObject* parent = nullptr);
    ~MixxxIntegration() override;

    bool initialize();
    void shutdown();

    // Deck control (decks 1..4)
    int deckCount() const;
    bool loadTrack(int deck, const QString& filePath);
    bool isDeckLoaded(int deck) const;
    bool isPlaying(int deck) const;
    QString trackPath(int deck) const;
    QString trackTitle(int deck) const;
    QString trackArtist(int deck) const;
    double trackDuration(int deck) const;
    double estimatedBpm(int deck) const;
    QVector<float> waveformPeaks(int deck, int numPeaks = 600) const;

    void play(int deck);
    void pause(int deck);
    void stop(int deck);
    void setPosition(int deck, double position); // 0.0 - 1.0
    double position(int deck) const;
    void setRate(int deck, double rate); // 0.25 - 4.0
    double rate(int deck) const;
    void setVolume(int deck, float volume); // 0.0 - 1.0
    float volume(int deck) const;
    void setEq(int deck, float high, float mid, float low);
    void setFilter(int deck, float frequency, float resonance);
    void triggerHotcue(int deck, int hotcue);
    void setHotcue(int deck, int hotcue, double position);
    void clearHotcue(int deck, int hotcue);
    double hotcuePosition(int deck, int hotcue) const;
    bool setLoop(int deck, bool enabled, double start, double end);
    void syncDeck(int deck);

    // Crossfader
    void setCrossfader(float value); // -1.0 (left) to 1.0 (right)
    float crossfader() const;

    // Headphone cue
    void setCue(int deck, bool enabled);
    bool cue(int deck) const;

    // Master output
    void setMasterVolume(float volume);
    float masterVolume() const;
    // Clear stale readings after a stream interruption or mode switch.
    void clearMasterLevels();
    float masterLevelLeft() const;
    float masterLevelRight() const;

    // Library
    void scanLibrary(const QStringList& directories);
    QVector<LibraryTrack> libraryTracks() const;
    QStringList searchLibrary(const QString& query);
    QStringList getCrates();
    QStringList getPlaylistTracks(const QString& playlistName);

    // Effects
    QStringList availableEffects() const;
    bool enableEffect(int deck, int effectSlot, const QString& effectName);
    void setEffectBypass(int deck, int effectSlot, bool bypass);
    void setEffectParameter(int deck, int effectSlot, const QString& param, float value);
    float effectParameter(int deck, int effectSlot, const QString& param) const;
    QString effectName(int deck, int effectSlot) const;
    bool isEffectEnabled(int deck, int effectSlot) const;

    // Recording (Mixxx master recording via FFmpeg)
    // The host can protect its current recording-project file from mix output.
    void setProtectedProjectPath(const QString& filePath);
    bool startRecording(const QString& filePath);
    // Returns false if finalizing failed, or a callback failure is pending.
    bool stopRecording();
    bool isRecording() const;

    // Broadcasting
    bool startBroadcast(const QString& server, int port, const QString& mount, const QString& password);
    void stopBroadcast();
    bool isBroadcasting() const;

    // Controller mapping
    bool loadControllerMapping(const QString& mappingName);
    QStringList availableMappings() const;

    // Direct DSP render (also called by AudioEngine callback; public for unit testing)
    void renderFrames(float* output, int frames, int outChannels, double sampleRate);

signals:
    void deckLoaded(int deck, const QString& trackPath);
    void deckPlayingChanged(int deck, bool playing);
    void deckPositionChanged(int deck, double position);
    void deckRateChanged(int deck, double rate);
    void deckVolumeChanged(int deck, float volume);
    void deckEqChanged(int deck, float high, float mid, float low);
    void deckEffectChanged(int deck, int slot, const QString& name, bool enabled);
    void deckEffectParameterChanged(int deck, int slot, const QString& parameter, float value);
    void crossfaderChanged(float value);
    void cueChanged(int deck, bool enabled);
    void masterVolumeChanged(float volume);
    void masterLevelsChanged(float left, float right);
    void libraryUpdated();
    void recordingStarted(const QString& filePath);
    void recordingStopped();
    void broadcastStarted();
    void broadcastStopped();
    void errorOccurred(const QString& message);

private:
    struct Impl;
    std::unique_ptr<Impl> pimpl;
};
