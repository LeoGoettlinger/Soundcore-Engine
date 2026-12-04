#pragma once

#include <QString>
#include <QMetaType>

struct AudioDevice
{
    QString id;
    QString name;
    int maxInputChannels = 0;
    int maxOutputChannels = 0;
    double defaultSampleRate = 48000.0;
    bool isDefaultInput = false;
    bool isDefaultOutput = false;
    QString hostApi; // "PortAudio", "JACK", "PipeWire"

    bool operator==(const AudioDevice& other) const { return id == other.id; }
    bool isValid() const { return !id.isEmpty() && (maxInputChannels > 0 || maxOutputChannels > 0); }
};

Q_DECLARE_METATYPE(AudioDevice)