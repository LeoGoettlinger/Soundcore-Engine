#pragma once

#include <QObject>
#include <QMap>
#include <QString>
#include <QVector>
#include <memory>

// Forward declarations for Mixxx types
namespace Mixxx {
    class Application;
    class ControllerManager;
    class EffectEngine;
    class Library;
    class PlaylistManager;
    class DeckController;
    class SamplerDeck;
}

class MixxxIntegration : public QObject
{
    Q_OBJECT
public:
    explicit MixxxIntegration(QObject* parent = nullptr);
    ~MixxxIntegration();

    bool initialize();
    void shutdown();

    // Deck control
    int deckCount() const;
    bool loadTrack(int deck, const QString& filePath);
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
    void setLoop(int deck, bool enabled, double start, double end);

    // Crossfader
    void setCrossfader(float value); // -1.0 (left) to 1.0 (right)
    float crossfader() const;

    // Headphone cue
    void setCue(int deck, bool enabled);
    bool cue(int deck) const;

    // Master output
    void setMasterVolume(float volume);
    float masterVolume() const;

    // Library
    QStringList searchLibrary(const QString& query);
    QStringList getCrates();
    QStringList getPlaylistTracks(const QString& playlistName);

    // Effects
    QStringList availableEffects() const;
    bool enableEffect(int deck, int effectSlot, const QString& effectName);
    void setEffectParameter(int deck, int effectSlot, const QString& param, float value);

    // Recording (Mixxx built-in)
    bool startRecording(const QString& filePath);
    void stopRecording();
    bool isRecording() const;

    // Broadcasting
    bool startBroadcast(const QString& server, int port, const QString& mount, const QString& password);
    void stopBroadcast();
    bool isBroadcasting() const;

    // Controller mapping
    bool loadControllerMapping(const QString& mappingName); // e.g., "Mixcast4"
    QStringList availableMappings() const;

signals:
    void deckLoaded(int deck, const QString& trackPath);
    void deckPlayingChanged(int deck, bool playing);
    void deckPositionChanged(int deck, double position);
    void deckRateChanged(int deck, double rate);
    void deckVolumeChanged(int deck, float volume);
    void deckEqChanged(int deck, float high, float mid, float low);
    void crossfaderChanged(float value);
    void cueChanged(int deck, bool enabled);
    void masterVolumeChanged(float volume);
    void recordingStarted(const QString& filePath);
    void recordingStopped();
    void broadcastStarted();
    void broadcastStopped();
    void errorOccurred(const QString& message);

private:
    struct Impl;
    std::unique_ptr<Impl> pimpl;
};