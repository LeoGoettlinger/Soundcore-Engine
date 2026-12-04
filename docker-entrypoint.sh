#!/bin/bash
# Docker entrypoint for Soundcore Engine

set -e

# Enable PulseAudio/PipeWire support if available
if [ -n "$PULSE_SERVER" ]; then
    echo "Using PulseAudio server: $PULSE_SERVER"
fi

# Set up X11 forwarding if DISPLAY is set
if [ -n "$DISPLAY" ]; then
    echo "X11 display: $DISPLAY"
    # Allow local connections
    xhost +local: 2>/dev/null || true
fi

# Check for USB devices (Mixcast 4)
if [ -d /dev/bus/usb ]; then
    echo "USB devices available:"
    lsusb | grep -i -E "tascam|rodecaster|mixcast|16d0|19f7" || echo "  No Mixcast/RODE devices detected"
fi

# Check audio devices
if [ -d /dev/snd ]; then
    echo "Audio devices:"
    ls /dev/snd/
fi

# Run the application
exec "$@"