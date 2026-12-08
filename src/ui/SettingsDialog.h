#pragma once

#include <QDialog>
#include <QComboBox>
#include <QSpinBox>
#include <QLineEdit>
#include <QListWidget>
#include <QCheckBox>
#include <QLabel>
#include <QPushButton>
#include <QTabWidget>

class MixxxIntegration;

class SettingsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SettingsDialog(MixxxIntegration* mixxx = nullptr, QWidget* parent = nullptr);
    ~SettingsDialog() override = default;

    void setCurrentTab(int index);

private slots:
    void onApply();
    void onAccept();
    void onTestAudio();
    void onAddMusicFolder();
    void onRemoveMusicFolder();
    void onRescanLibrary();
    void updateStreamingStatus();

private:
    void setupUi();
    QWidget* createAudioTab();
    QWidget* createLibraryTab();
    QWidget* createStreamingTab();
    QWidget* createMixcastTab();
    void loadFromSettings();
    void updateAudioStatus();

    MixxxIntegration* m_mixxx = nullptr;
    QTabWidget* m_tabs = nullptr;

    // Audio
    QComboBox* m_inputDeviceCombo = nullptr;
    QComboBox* m_outputDeviceCombo = nullptr;
    QComboBox* m_sampleRateCombo = nullptr;
    QComboBox* m_bufferSizeCombo = nullptr;
    QLabel* m_latencyInfoLabel = nullptr;
    QLabel* m_audioStatusLabel = nullptr;
    QPushButton* m_retryAudioButton = nullptr;

    // Library & UI
    QListWidget* m_libraryPathsList = nullptr;
    QComboBox* m_startModeCombo = nullptr;
    QComboBox* m_themeCombo = nullptr;

    // Streaming
    QLineEdit* m_spotifyClientId = nullptr;
    QLineEdit* m_spotifyClientSecret = nullptr;
    QLineEdit* m_spotifyRedirectUri = nullptr;
    QLabel* m_spotifyStatusLabel = nullptr;
    QPushButton* m_spotifyAuthBtn = nullptr;

    QLineEdit* m_tidalClientId = nullptr;
    QLineEdit* m_tidalClientSecret = nullptr;
    QLineEdit* m_tidalCountryCode = nullptr;
    QLabel* m_tidalStatusLabel = nullptr;
    QPushButton* m_tidalAuthBtn = nullptr;

    // Mixcast
    QCheckBox* m_mixcastAutoConnect = nullptr;
    QLabel* m_mixcastStatusLabel = nullptr;
};
