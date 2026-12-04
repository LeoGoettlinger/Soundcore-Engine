#include "DjModeWidget.h"
#include "MixxxIntegration.h"
#include "WaveformWidget.h"
#include "LibraryBrowser.h"
#include "EffectsPanel.h"
#include "DeckWidget.h"
#include "core/audio/AudioEngine.h"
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
#include <QFileDialog>
#include <QStandardPaths>
#include <QApplication>
#include <QMessageBox>
#include <QLineEdit>
#include <QHeaderView>
#include <QFileDialog>
#include <QMessageBox>
#include <QStyle>
#include <QDebug>

DjModeWidget::DjModeWidget(MixxxIntegration* mixxx, QWidget* parent)
    : QWidget(parent), m_mixxx(mixxx)
{
    setupUi();

    if (m_mixxx) {
        connect(m_mixxx, &MixxxIntegration::deckLoaded, this, &DjModeWidget::onMixxxDeckLoaded);
        connect(m_mixxx, &MixxxIntegration::deckPlayingChanged, this, &DjModeWidget::onMixxxDeckPlayingChanged);
        connect(m_mixxx, &MixxxIntegration::deckPositionChanged, this, &DjModeWidget::onMixxxDeckPositionChanged);
        connect(m_mixxx, &MixxxIntegration::crossfaderChanged, this, &DjModeWidget::onMixxxCrossfaderChanged);
        connect(m_mixxx, &MixxxIntegration::masterVolumeChanged, this, [this](float v) {
            if (m_masterVolume) m_masterVolume->setValue(int(v * 100));
        });
    }
}

DjModeWidget::~DjModeWidget() = default;

void DjModeWidget::setAudioEngine(class AudioEngine* engine)
{
    m_audioEngine = engine;
    for (int i = 0; i < 4; ++i) {
        if (m_deckWidgets[i]) {
            m_deckWidgets[i]->setAudioEngine(engine);
        }
    }
}

void DjModeWidget::setupUi()
{
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    // Menu/Toolbar area
    setupMenuBar();
    mainLayout->setMenuBar(m_menuBar);
    mainLayout->addWidget(m_toolBar);

    // Main splitter: Library (left) | Decks + Mixer (center) | Effects (right)
    m_mainSplitter = new QSplitter(Qt::Horizontal);
    mainLayout->addWidget(m_mainSplitter, 1);

    // Left: Library Browser
    setupLibraryBrowser();
    m_mainSplitter->addWidget(m_libraryArea);

    // Center: Decks + Mixer
    setupDeckWidgets();
    m_mainSplitter->addWidget(m_deckArea);

    // Right: Effects
    setupEffectsPanel();
    m_mainSplitter->addWidget(m_effectsArea);

    // Set splitter sizes (library: 250, decks: 900, effects: 300)
    m_mainSplitter->setSizes({250, 900, 300});
    m_mainSplitter->setCollapsible(0, true);
    m_mainSplitter->setCollapsible(2, true);

    // Bottom: Transport bar
    setupTransportControls();
    mainLayout->addWidget(m_mixerArea);
}

void DjModeWidget::setupMenuBar()
{
    m_menuBar = new QMenuBar(this);

    // File menu
    auto* fileMenu = m_menuBar->addMenu(tr("&File"));
    fileMenu->addAction(tr("&Load Track..."), this, [this]() {
        QString file = QFileDialog::getOpenFileName(this, tr("Load Track"),
            QString(), tr("Audio Files (*.mp3 *.wav *.flac *.ogg *.aac)"));
        if (!file.isEmpty()) {
            // Load to first stopped deck
            for (int i = 1; i <= 4; ++i) {
                if (!m_mixxx || !m_mixxx->volume(i)) { // simplified check
                    if (m_mixxx) m_mixxx->loadTrack(i, file);
                    break;
                }
            }
        }
    });
    fileMenu->addSeparator();
    fileMenu->addAction(tr("&Record Mix..."), this, &DjModeWidget::onRecordButtonClicked);
    fileMenu->addSeparator();
    fileMenu->addAction(tr("E&xit"), qApp, &QApplication::quit);

    // View menu
    auto* viewMenu = m_menuBar->addMenu(tr("&View"));
    viewMenu->addAction(tr("&Library"), m_libraryArea, &QWidget::setVisible);
    viewMenu->addAction(tr("&Effects"), m_effectsArea, &QWidget::setVisible);

    // Audio menu
    auto* audioMenu = m_menuBar->addMenu(tr("&Audio"));
    audioMenu->addAction(tr("&Audio Settings..."), this, []() {
        // TODO: Show audio settings dialog
    });

    // Toolbar
    m_toolBar = new QToolBar(this);
    m_toolBar->setIconSize(QSize(24, 24));
    m_toolBar->addAction(style()->standardIcon(QStyle::SP_MediaPlay), tr("Play"), this, [](){});
    m_toolBar->addAction(style()->standardIcon(QStyle::SP_MediaPause), tr("Pause"), this, [](){});
    m_toolBar->addAction(style()->standardIcon(QStyle::SP_MediaStop), tr("Stop"), this, [](){});
    m_toolBar->addSeparator();
    m_toolBar->addAction(style()->standardIcon(QStyle::SP_DialogSaveButton), tr("Record"), this, &DjModeWidget::onRecordButtonClicked);
}

void DjModeWidget::setupDeckWidgets()
{
    m_deckArea = new QWidget();
    auto* deckLayout = new QVBoxLayout(m_deckArea);
    deckLayout->setContentsMargins(4, 4, 4, 4);
    deckLayout->setSpacing(4);

    // Top: Waveform overview
    m_mainWaveform = new WaveformWidget();
    m_mainWaveform->setMinimumHeight(120);
    m_mainWaveform->setMaximumHeight(180);
    deckLayout->addWidget(m_mainWaveform);

    // Decks in horizontal splitter
    m_deckSplitter = new QSplitter(Qt::Horizontal);
    deckLayout->addWidget(m_deckSplitter, 1);

    for (int i = 0; i < 4; ++i) {
        m_deckWidgets[i] = new DeckWidget(i + 1, m_mixxx);
        m_deckSplitter->addWidget(m_deckWidgets[i]);

        // Connect deck signals
        connect(m_deckWidgets[i], &DeckWidget::playRequested, this, [this, i](bool play) {
            if (m_mixxx) play ? m_mixxx->play(i + 1) : m_mixxx->pause(i + 1);
        });
        connect(m_deckWidgets[i], &DeckWidget::cueRequested, this, [this, i](bool cue) {
            if (m_mixxx) m_mixxx->setCue(i + 1, cue);
        });
        connect(m_deckWidgets[i], &DeckWidget::syncRequested, this, [this, i]() {
            // TODO: Implement sync
        });
        connect(m_deckWidgets[i], &DeckWidget::volumeChanged, this, [this, i](float vol) {
            if (m_mixxx) m_mixxx->setVolume(i + 1, vol);
        });
        connect(m_deckWidgets[i], &DeckWidget::pitchChanged, this, [this, i](double pitch) {
            if (m_mixxx) m_mixxx->setRate(i + 1, pitch);
        });
        connect(m_deckWidgets[i], &DeckWidget::eqChanged, this, [this, i](float h, float m, float l) {
            if (m_mixxx) m_mixxx->setEq(i + 1, h, m, l);
        });
        connect(m_deckWidgets[i], &DeckWidget::filterChanged, this, [this, i](float freq, float res) {
            if (m_mixxx) m_mixxx->setFilter(i + 1, freq, res);
        });
        connect(m_deckWidgets[i], &DeckWidget::hotcueTriggered, this, [this, i](int cue) {
            if (m_mixxx) m_mixxx->triggerHotcue(i + 1, cue);
        });
        connect(m_deckWidgets[i], &DeckWidget::trackLoadRequested, this, [this, i](const QString& path) {
            if (m_mixxx) m_mixxx->loadTrack(i + 1, path);
        });
    }

    m_deckSplitter->setSizes({300, 300, 300, 300});
    m_deckSplitter->setChildrenCollapsible(false);
}

void DjModeWidget::setupLibraryBrowser()
{
    m_libraryArea = new QWidget();
    auto* layout = new QVBoxLayout(m_libraryArea);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    // Search box
    m_searchBox = new QLineEdit();
    m_searchBox->setPlaceholderText(tr("Search library..."));
    connect(m_searchBox, &QLineEdit::textChanged, this, [this](const QString& text) {
        // TODO: Filter library
        if (m_libraryBrowser) m_libraryBrowser->search(text);
    });
    layout->addWidget(m_searchBox);

    // Crates/Playlists tree
    m_crateTree = new QTreeView();
    m_crateTree->setHeaderHidden(true);
    m_crateModel = new QStandardItemModel();
    m_crateModel->setHorizontalHeaderLabels({tr("Library")});
    m_crateTree->setModel(m_crateModel);

    // Populate with dummy data
    auto* rootItem = m_crateModel->invisibleRootItem();
    auto* tracksItem = new QStandardItem(tr("Tracks"));
    auto* playlistsItem = new QStandardItem(tr("Playlists"));
    auto* cratesItem = new QStandardItem(tr("Crates"));
    auto* historyItem = new QStandardItem(tr("History"));
    rootItem->appendRow(tracksItem);
    rootItem->appendRow(playlistsItem);
    rootItem->appendRow(cratesItem);
    rootItem->appendRow(historyItem);

    // Add some dummy playlists
    playlistsItem->appendRow(new QStandardItem(tr("All Tracks")));
    playlistsItem->appendRow(new QStandardItem(tr("Recently Added")));
    playlistsItem->appendRow(new QStandardItem(tr("Most Played")));

    layout->addWidget(m_crateTree, 1);

    // Track table
    m_trackTable = new QTableView();
    m_trackTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_trackTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_trackTable->setAlternatingRowColors(true);
    m_trackTable->horizontalHeader()->setStretchLastSection(true);
    m_trackTable->verticalHeader()->setVisible(false);
    m_trackTable->setShowGrid(false);

    m_trackModel = new QStandardItemModel();
    m_trackModel->setHorizontalHeaderLabels({tr("Title"), tr("Artist"), tr("BPM"), tr("Key"), tr("Duration")});
    m_trackTable->setModel(m_trackModel);

    // Add dummy tracks
    QStringList titles = {"Midnight Drive", "Neon Dreams", "Synthwave Sunset", "Electric Pulse", "Digital Horizon"};
    QStringList artists = {"DJ Synth", "Neon Rider", "Wave Runner", "Circuit Breaker", "Pixel Pilot"};
    for (int i = 0; i < 5; ++i) {
        QList<QStandardItem*> row;
        row << new QStandardItem(titles[i]);
        row << new QStandardItem(artists[i]);
        row << new QStandardItem(QString::number(120 + i * 4));
        row << new QStandardItem(QString("Am %1").arg(i + 1));
        row << new QStandardItem(QString("%1:%2").arg(4 + i).arg(30 + i * 10, 2, 10, QChar('0')));
        for (auto* item : row) item->setEditable(false);
        m_trackModel->appendRow(row);
    }

    layout->addWidget(m_trackTable, 2);

    connect(m_trackTable, &QTableView::doubleClicked, this, &DjModeWidget::onLibraryTrackDoubleClicked);
}

void DjModeWidget::setupEffectsPanel()
{
    m_effectsArea = new QWidget();
    auto* layout = new QVBoxLayout(m_effectsArea);
    layout->setContentsMargins(4, 4, 4, 4);

    QLabel* label = new QLabel(tr("Effects Rack"));
    label->setStyleSheet("font-weight: bold; font-size: 14px;");
    layout->addWidget(label);

    m_effectsPanel = new EffectsPanel(m_mixxx);
    layout->addWidget(m_effectsPanel, 1);
}

void DjModeWidget::setupTransportControls()
{
    m_mixerArea = new QWidget();
    m_mixerArea->setFixedHeight(100);
    m_mixerArea->setStyleSheet("background-color: #1e1e1e; border-top: 1px solid #333;");

    auto* layout = new QHBoxLayout(m_mixerArea);
    layout->setContentsMargins(8, 4, 8, 4);
    layout->setSpacing(16);

    // Crossfader
    auto* cfLayout = new QVBoxLayout();
    cfLayout->addWidget(new QLabel(tr("CROSSFADER"), this), 0, Qt::AlignHCenter);
    m_crossfader = new QSlider(Qt::Horizontal);
    m_crossfader->setRange(-100, 100);
    m_crossfader->setValue(0);
    m_crossfader->setFixedWidth(200);
    connect(m_crossfader, &QSlider::valueChanged, this, [this](int v) {
        if (m_mixxx) m_mixxx->setCrossfader(v / 100.0f);
    });
    cfLayout->addWidget(m_crossfader, 0, Qt::AlignHCenter);
    layout->addLayout(cfLayout);

    layout->addStretch();

    // Master volume
    auto* masterLayout = new QVBoxLayout();
    masterLayout->addWidget(new QLabel(tr("MASTER"), this), 0, Qt::AlignHCenter);
    m_masterVolume = new QSlider(Qt::Vertical);
    m_masterVolume->setRange(0, 100);
    m_masterVolume->setValue(80);
    m_masterVolume->setFixedHeight(80);
    m_masterVolume->setInvertedAppearance(true);
    connect(m_masterVolume, &QSlider::valueChanged, this, [this](int v) {
        if (m_mixxx) m_mixxx->setMasterVolume(v / 100.0f);
    });
    masterLayout->addWidget(m_masterVolume, 0, Qt::AlignHCenter);
    layout->addLayout(masterLayout);

    // Record / Broadcast buttons
    auto* btnLayout = new QVBoxLayout();
    m_recordButton = new QPushButton(tr("● REC"));
    m_recordButton->setCheckable(true);
    m_recordButton->setStyleSheet("QPushButton { background: #2a2a2a; color: #fff; border: 1px solid #444; padding: 8px 16px; border-radius: 4px; }"
                                  "QPushButton:checked { background: #cc0000; color: #fff; }");
    connect(m_recordButton, &QPushButton::toggled, this, &DjModeWidget::onRecordButtonClicked);
    btnLayout->addWidget(m_recordButton);

    m_broadcastButton = new QPushButton(tr("📡 LIVE"));
    m_broadcastButton->setCheckable(true);
    m_broadcastButton->setStyleSheet("QPushButton { background: #2a2a2a; color: #fff; border: 1px solid #444; padding: 8px 16px; border-radius: 4px; }"
                                     "QPushButton:checked { background: #00aa00; color: #fff; }");
    connect(m_broadcastButton, &QPushButton::toggled, this, [this](bool on) {
        if (m_mixxx) {
            if (on) m_mixxx->startBroadcast("localhost", 8000, "/stream", "password");
            else m_mixxx->stopBroadcast();
        }
    });
    btnLayout->addWidget(m_broadcastButton);
    layout->addLayout(btnLayout);
}

void DjModeWidget::onMixxxDeckLoaded(int deck, const QString& path)
{
    if (deck >= 1 && deck <= 4 && m_deckWidgets[deck - 1]) {
        m_deckWidgets[deck - 1]->setTrackInfo(path);
    }
    emit trackLoaded(deck, path);
}

void DjModeWidget::onMixxxDeckPlayingChanged(int deck, bool playing)
{
    if (deck >= 1 && deck <= 4 && m_deckWidgets[deck - 1]) {
        m_deckWidgets[deck - 1]->setPlaying(playing);
    }
}

void DjModeWidget::onMixxxDeckPositionChanged(int deck, double position)
{
    if (deck >= 1 && deck <= 4 && m_deckWidgets[deck - 1]) {
        m_deckWidgets[deck - 1]->setPosition(position);
    }
}

void DjModeWidget::onMixxxCrossfaderChanged(float value)
{
    if (m_crossfader) {
        m_crossfader->blockSignals(true);
        m_crossfader->setValue(int(value * 100));
        m_crossfader->blockSignals(false);
    }
}

void DjModeWidget::onLibraryTrackDoubleClicked(const QModelIndex& index)
{
    if (!index.isValid() || !m_mixxx)
        return;

    QString title = m_trackModel->data(m_trackModel->index(index.row(), 0)).toString();
    QString artist = m_trackModel->data(m_trackModel->index(index.row(), 1)).toString();

    // Find first available deck
    for (int i = 1; i <= 4; ++i) {
        if (!m_mixxx->volume(i)) { // simplified
            QString dummyPath = QString("/music/%1 - %2.mp3").arg(artist, title);
            m_mixxx->loadTrack(i, dummyPath);
            break;
        }
    }
}

void DjModeWidget::onRecordButtonClicked()
{
    if (!m_mixxx)
        return;

    if (m_recordButton->isChecked()) {
        QString file = QFileDialog::getSaveFileName(this, tr("Save Recording"),
            QStandardPaths::writableLocation(QStandardPaths::MusicLocation) + "/mix.wav",
            tr("WAV (*.wav);;FLAC (*.flac);;MP3 (*.mp3)"));
        if (!file.isEmpty()) {
            m_mixxx->startRecording(file);
        } else {
            m_recordButton->blockSignals(true);
            m_recordButton->setChecked(false);
            m_recordButton->blockSignals(false);
        }
    } else {
        m_mixxx->stopRecording();
    }
}