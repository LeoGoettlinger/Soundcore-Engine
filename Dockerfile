# Build stage
FROM ubuntu:24.04 AS builder

ARG DEBIAN_FRONTEND=noninteractive

# Install build dependencies
RUN apt-get update && apt-get install -y \
    cmake ninja-build \
    g++ gcc \
    qt6-base-dev qt6-multimedia-dev qt6-tools-dev \
    libportaudio2 portaudio19-dev \
    libusb-1.0-0-dev \
    libhidapi-dev \
    libavformat-dev libavcodec-dev libavutil-dev libswresample-dev \
    libsqlite3-dev \
    libsoxr-dev \
    libjack-jackd2-dev \
    git \
    pkg-config \
    python3 \
    && rm -rf /var/lib/apt/lists/*

# Set up build directory
WORKDIR /build

# Copy source
COPY . .

# Build (third_party submodules are reference-only and not required to build)
RUN ./build.sh

# Runtime stage
FROM ubuntu:24.04 AS runtime

ARG DEBIAN_FRONTEND=noninteractive

# Install runtime dependencies
RUN apt-get update && apt-get install -y \
    libqt6widgets6 libqt6multimedia6 libqt6sql6 libqt6sql6-sqlite libqt6network6 \
    libportaudio2 \
    libusb-1.0-0 \
    libhidapi-hidraw0 \
    libavformat60 libavcodec60 libavutil58 libswresample4 \
    libsqlite3-0 \
    libsoxr0 \
    libjack-jackd2-0 \
    libgl1 \
    libxcb-cursor0 \
    libxcb-icccm4 \
    libxcb-image0 \
    libxcb-keysyms1 \
    libxcb-randr0 \
    libxcb-render-util0 \
    libxcb-shape0 \
    libxcb-xfixes0 \
    libxcb-xinerama0 \
    libxcb-xkb1 \
    libxkbcommon-x11-0 \
    usbutils \
    && rm -rf /var/lib/apt/lists/*

# Create non-root user
RUN groupadd -r appuser && useradd -r -g appuser appuser

# Copy built application
COPY --from=builder /build/install /opt/soundcore-engine

# Set up permissions for USB devices
RUN usermod -a -G audio,plugdev appuser

# Create entrypoint
COPY docker-entrypoint.sh /entrypoint.sh
RUN chmod +x /entrypoint.sh

USER appuser
WORKDIR /home/appuser

ENTRYPOINT ["/entrypoint.sh"]
CMD ["/opt/soundcore-engine/bin/SoundcoreEngine"]