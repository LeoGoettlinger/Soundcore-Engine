#pragma once

#include <QFile>
#include <QFileInfo>
#include <QString>
#include <filesystem>
#include <system_error>

namespace AudioFileSafety {
// Covers the same pathname as well as symlink and hard-link aliases. This is
// a best-effort check; external processes can still replace paths concurrently.
inline bool sameFile(const QString& first, const QString& second)
{
    if (first.isEmpty() || second.isEmpty()) return false;
    if (QFileInfo(first).absoluteFilePath() == QFileInfo(second).absoluteFilePath()) return true;
    std::error_code error;
    return std::filesystem::equivalent(
        std::filesystem::path(QFile::encodeName(first).constData()),
        std::filesystem::path(QFile::encodeName(second).constData()), error);
}
}
