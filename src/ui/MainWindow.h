#pragma once

#include <QMainWindow>
#include <QStackedWidget>
#include <QComboBox>
#include <QToolBar>
#include <QMenuBar>
#include <QStatusBar>
#include <QCloseEvent>
#include <QLabel>

class AudioEngine;
class MixxxIntegration;
class AudacityIntegration;
class Mixcast4Manager;
class DjModeWidget;
class RecordModeWidget;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onModeChanged(int index);
    void onAudioSettingChanged(const QString& key, const QVariant& value);
    void applySavedAudioSettings();
    void onMixcastConnected();
    void onMixcastDisconnected();
    void onErrorOccurred(const QString& message);
    void openSettingsDialog(int tabIndex = 0);
    void openMixcastPanel();

private:
    void syncModeUi(int index);
    void setupUi();
    void setupMenuBar();
    void setupToolBar();
    void setupStatusBar();
    void loadSettings();
    void saveSettings();

    AudioEngine* m_audioEngine = nullptr;
    MixxxIntegration* m_mixxxIntegration = nullptr;
    AudacityIntegration* m_audacityIntegration = nullptr;
    Mixcast4Manager* m_mixcastManager = nullptr;

    QStackedWidget* m_stackedWidget = nullptr;
    DjModeWidget* m_djWidget = nullptr;
    RecordModeWidget* m_recordWidget = nullptr;

    QComboBox* m_modeComboBox = nullptr;
    enum class AppMode { DJ = 0, Recording = 1 };
    AppMode m_currentMode = AppMode::DJ;

    QAction* m_audioSettingsAction = nullptr;
    QAction* m_mixcastSettingsAction = nullptr;
    QLabel* m_statusLabel = nullptr;
    QLabel* m_latencyLabel = nullptr;
    QLabel* m_sampleRateLabel = nullptr;
};
