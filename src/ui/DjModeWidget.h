#pragma once

#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QTableView>
#include <QTreeView>
#include <QStandardItemModel>
#include <QPushButton>
#include <QSlider>
#include <QLabel>
#include <QComboBox>
#include <QTabWidget>
#include <QMenuBar>
#include <QToolBar>
#include <QLineEdit>

class MixxxIntegration;
class WaveformWidget;
class LibraryBrowser;
class EffectsPanel;
class DeckWidget;

class DjModeWidget : public QWidget
{
    Q_OBJECT
public:
    explicit DjModeWidget(MixxxIntegration* mixxx, QWidget* parent = nullptr);
    ~DjModeWidget() override;

    void setAudioEngine(class AudioEngine* engine);

signals:
    void trackLoaded(int deck, const QString& path);
    void recordRequested(bool start);

private slots:
    void onMixxxDeckLoaded(int deck, const QString& path);
    void onMixxxDeckPlayingChanged(int deck, bool playing);
    void onMixxxDeckPositionChanged(int deck, double position);
    void onMixxxCrossfaderChanged(float value);
    void onLibraryTrackDoubleClicked(const QModelIndex& index);
    void onRecordButtonClicked();

private:
    void setupUi();
    void setupDeckWidgets();
    void setupLibraryBrowser();
    void setupEffectsPanel();
    void setupTransportControls();
    void setupMenuBar();

    MixxxIntegration* m_mixxx = nullptr;
    class AudioEngine* m_audioEngine = nullptr;

    // UI Components
    QWidget* m_deckArea = nullptr;
    QWidget* m_mixerArea = nullptr;
    QWidget* m_libraryArea = nullptr;
    QWidget* m_effectsArea = nullptr;
    QSplitter* m_mainSplitter = nullptr;
    QSplitter* m_deckSplitter = nullptr;

    DeckWidget* m_deckWidgets[4] = {nullptr, nullptr, nullptr, nullptr};
    LibraryBrowser* m_libraryBrowser = nullptr;
    EffectsPanel* m_effectsPanel = nullptr;
    WaveformWidget* m_mainWaveform = nullptr;

    // Transport
    QPushButton* m_playButtons[4] = {nullptr};
    QPushButton* m_cueButtons[4] = {nullptr};
    QPushButton* m_syncButtons[4] = {nullptr};
    QSlider* m_pitchSliders[4] = {nullptr};
    QSlider* m_volumeSliders[4] = {nullptr};
    QSlider* m_eqHighSliders[4] = {nullptr};
    QSlider* m_eqMidSliders[4] = {nullptr};
    QSlider* m_eqLowSliders[4] = {nullptr};
    QSlider* m_filterSliders[4] = {nullptr};

    // Crossfader
    QSlider* m_crossfader = nullptr;

    // Master
    QSlider* m_masterVolume = nullptr;
    QPushButton* m_recordButton = nullptr;
    QPushButton* m_broadcastButton = nullptr;

    // Library
    QTreeView* m_crateTree = nullptr;
    QTableView* m_trackTable = nullptr;
    QStandardItemModel* m_crateModel = nullptr;
    QStandardItemModel* m_trackModel = nullptr;
    QLineEdit* m_searchBox = nullptr;

    // Menus
    QMenuBar* m_menuBar = nullptr;
    QToolBar* m_toolBar = nullptr;
};