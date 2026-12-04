#!/bin/bash
# Build script for Soundcore Engine

set -e

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${PROJECT_DIR}/build"
INSTALL_DIR="${PROJECT_DIR}/install"

echo "Building Soundcore Engine..."
echo "Project: ${PROJECT_DIR}"
echo "Build: ${BUILD_DIR}"

# Create build directory
mkdir -p "${BUILD_DIR}"
cd "${BUILD_DIR}"

# Configure with CMake
cmake "${PROJECT_DIR}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${INSTALL_DIR}" \
    -G Ninja \
    "$@"

# Build
cmake --build . --parallel $(nproc)

# Install
cmake --install .

echo "Build complete!"
echo "Executable: ${INSTALL_DIR}/bin/SoundcoreEngine"