#include "StreamingBrowser.h"
#include "dj/MixxxIntegration.h"
#include "streaming/spotify/SpotifyManager.h"
#include "streaming/tidal/TidalManager.h"
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMenu>
#include <QMessageBox>
#include <QVBoxLayout>

StreamingBrowser::StreamingBrowser(MixxxIntegration* mixxx, QWidget* parent)
    : QWidget(parent), m_mixxx(mixxx)
{
    setupUi();
    updateAuthStatus();

    auto& sp = SpotifyManager::instance();
    connect(&sp, &SpotifyManager::authenticated, this, [this]() {
        updateAuthStatus();
        SpotifyManager::instance().playback()->fetchDevices();
    });
    connect(&sp, &SpotifyManager::authenticationFailed, this, [this](const QString& err) {
        m_authStatus->setText(tr("Error: %1").arg(err));
        m_authStatus->setStyleSheet("color: #ff6666;");
    });
    connect(sp.search(), &SpotifySearch::searchResults, this, [this](const QVector<SpotifySearch::Track>& tracks) {
        if (m_serviceCombo->currentIndex() != 0) return;
        m_model->removeRows(0, m_model->rowCount());
        for (const auto& t : tracks) {
            int sec = t.durationMs / 1000;
            QList<QStandardItem*> row;
            row << new QStandardItem(t.name)
                << new QStandardItem(t.artist)
                << new QStandardItem(QString("%1:%2").arg(sec / 60).arg(sec % 60, 2, 10, QChar('0')))
                << new QStandardItem(t.previewUrl.isEmpty() ? tr("Connect") : tr("Preview+Connect"));
            for (auto* item : row) {
                item->setEditable(false);
                item->setData("spotify", Qt::UserRole);
                item->setData(t.uri, Qt::UserRole + 1);
                item->setData(t.previewUrl, Qt::UserRole + 2);
                item->setData(t.name, Qt::UserRole + 3);
            }
            m_model->appendRow(row);
        }
        emit statusMessage(tr("Spotify: %1 tracks found").arg(tracks.size()));
    });
    connect(sp.search(), &SpotifySearch::errorOccurred, this, [this](const QString& err) {
        emit statusMessage(tr("Spotify search error: %1").arg(err));
    });
    connect(sp.playback(), &SpotifyPlayback::devicesUpdated, this, [this](const QVector<SpotifyPlayback::Device>& devs) {
        m_deviceCombo->clear();
        for (const auto& d : devs) {
            m_deviceCombo->addItem(QString("%1 (%2)%3").arg(d.name, d.type, d.isActive ? " *" : ""), d.id);
        }
        if (devs.isEmpty()) {
            m_deviceCombo->addItem(tr("No active Spotify Connect device"), "");
        }
    });
    connect(sp.playback(), &SpotifyPlayback::previewDownloaded, this, [this](const QString& path, const QString& title) {
        int deck = m_pendingDeckByTitle.contains(title) ? m_pendingDeckByTitle.take(title) : m_pendingDeckLoad;
        if (m_mixxx && m_mixxx->loadTrack(deck, path)) {
            m_mixxx->play(deck);
            emit statusMessage(tr("Loaded Spotify preview '%1' to Deck %2").arg(title).arg(deck));
        }
    });
    connect(sp.playback(), &SpotifyPlayback::errorOccurred, this, [this](const QString& err) {
        emit statusMessage(err);
    });

    auto& td = TidalManager::instance();
    connect(&td, &TidalManager::authenticated, this, &StreamingBrowser::updateAuthStatus);
    connect(&td, &TidalManager::loggedOut, this, &StreamingBrowser::updateAuthStatus);
    connect(&td, &TidalManager::authenticationFailed, this, [this](const QString& err) {
        m_authStatus->setText(tr("Error: %1").arg(err));
        m_authStatus->setStyleSheet("color: #ff6666;");
    });
    connect(&td, &TidalManager::searchResults, this, [this](const QVector<TidalManager::Track>& tracks) {
        if (m_serviceCombo->currentIndex() != 1) return;
        m_model->removeRows(0, m_model->rowCount());
        for (const auto& t : tracks) {
            QList<QStandardItem*> row;
            row << new QStandardItem(t.title)
                << new QStandardItem(t.artist)
                << new QStandardItem(QString("%1:%2").arg(t.duration / 60).arg(t.duration % 60, 2, 10, QChar('0')))
                << new QStandardItem(t.audioQuality.isEmpty() ? tr("Tidal") : t.audioQuality);
            for (auto* item : row) {
                item->setEditable(false);
                item->setData("tidal", Qt::UserRole);
                item->setData(t.id, Qt::UserRole + 1);
                item->setData(QString(), Qt::UserRole + 2);
                item->setData(t.title, Qt::UserRole + 3);
            }
            m_model->appendRow(row);
        }
        emit statusMessage(tr("Tidal: %1 tracks found").arg(tracks.size()));
    });
    connect(&td, &TidalManager::streamReady, this, [this](const QString& path, const QString& title) {
        int deck = m_pendingDeckByTitle.contains(title) ? m_pendingDeckByTitle.take(title) : m_pendingDeckLoad;
        if (m_mixxx && m_mixxx->loadTrack(deck, path)) {
            m_mixxx->play(deck);
            emit statusMessage(tr("Loaded Tidal '%1' to Deck %2").arg(title).arg(deck));
        }
    });
    connect(&td, &TidalManager::errorOccurred, this, [this](const QString& err) {
        emit statusMessage(tr("Tidal error: %1").arg(err));
    });
}

void StreamingBrowser::setupUi()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(6);

    auto* topRow = new QHBoxLayout();
    m_serviceCombo = new QComboBox(this);
    m_serviceCombo->addItems({"Spotify", "Tidal"});
    connect(m_serviceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &StreamingBrowser::onServiceChanged);
    topRow->addWidget(m_serviceCombo);

    m_loginBtn = new QPushButton(tr("Login"), this);
    connect(m_loginBtn, &QPushButton::clicked, this, &StreamingBrowser::onLoginClicked);
    topRow->addWidget(m_loginBtn);

    m_settingsBtn = new QPushButton(tr("Keys..."), this);
    m_settingsBtn->setToolTip(tr("Configure Spotify/Tidal Client IDs"));
    connect(m_settingsBtn, &QPushButton::clicked, this, &StreamingBrowser::openStreamingSettingsRequested);
    topRow->addWidget(m_settingsBtn);
    layout->addLayout(topRow);

    m_authStatus = new QLabel(this);
    m_authStatus->setWordWrap(true);
    layout->addWidget(m_authStatus);

    auto* deviceRow = new QHBoxLayout();
    m_deviceCombo = new QComboBox(this);
    m_deviceCombo->addItem(tr("Spotify Connect Device (auto)"), "");
    connect(m_deviceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        QString devId = m_deviceCombo->itemData(idx).toString();
        if (!devId.isEmpty()) {
            SpotifyManager::instance().playback()->setActiveDevice(devId);
        }
    });
    deviceRow->addWidget(m_deviceCombo, 1);

    m_refreshDevicesBtn = new QPushButton(tr("↻"), this);
    m_refreshDevicesBtn->setFixedWidth(28);
    m_refreshDevicesBtn->setToolTip(tr("Refresh Spotify Connect devices"));
    connect(m_refreshDevicesBtn, &QPushButton::clicked, this, [this]() {
        if (SpotifyManager::instance().isAuthenticated()) {
            SpotifyManager::instance().playback()->fetchDevices();
        } else {
            emit statusMessage(tr("Login to Spotify first to list Connect devices"));
        }
    });
    deviceRow->addWidget(m_refreshDevicesBtn);
    layout->addLayout(deviceRow);

    auto* searchRow = new QHBoxLayout();
    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setPlaceholderText(tr("Search tracks on Spotify / Tidal..."));
    connect(m_searchEdit, &QLineEdit::returnPressed, this, &StreamingBrowser::onSearchClicked);
    m_searchBtn = new QPushButton(tr("Go"), this);
    connect(m_searchBtn, &QPushButton::clicked, this, &StreamingBrowser::onSearchClicked);
    searchRow->addWidget(m_searchEdit, 1);
    searchRow->addWidget(m_searchBtn);
    layout->addLayout(searchRow);

    m_resultsTable = new QTableView(this);
    m_resultsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_resultsTable->setAlternatingRowColors(true);
    m_resultsTable->verticalHeader()->setVisible(false);
    m_resultsTable->horizontalHeader()->setStretchLastSection(true);
    m_resultsTable->setContextMenuPolicy(Qt::CustomContextMenu);

    m_model = new QStandardItemModel(this);
    m_model->setHorizontalHeaderLabels({tr("Title"), tr("Artist"), tr("Time"), tr("Mode")});
    m_resultsTable->setModel(m_model);

    connect(m_resultsTable, &QTableView::doubleClicked, this, &StreamingBrowser::onResultDoubleClicked);
    connect(m_resultsTable, &QTableView::customContextMenuRequested, this, [this](const QPoint& pos) {
        QModelIndex idx = m_resultsTable->indexAt(pos);
        if (!idx.isValid()) return;
        QMenu menu(this);
        for (int d = 1; d <= 4; ++d) {
            menu.addAction(tr("Load / Preview on Deck %1").arg(d), this, [this, d]() {
                loadSelectedRowToDeck(d);
            });
        }
        menu.exec(m_resultsTable->viewport()->mapToGlobal(pos));
    });
    layout->addWidget(m_resultsTable, 1);
}

void StreamingBrowser::onServiceChanged(int index)
{
    bool isSpotify = (index == 0);
    m_deviceCombo->setVisible(isSpotify);
    if (m_refreshDevicesBtn) m_refreshDevicesBtn->setVisible(isSpotify);
    updateAuthStatus();
    if (isSpotify && SpotifyManager::instance().isAuthenticated()) {
        SpotifyManager::instance().playback()->fetchDevices();
    }
}

void StreamingBrowser::updateAuthStatus()
{
    bool isSpotify = (m_serviceCombo->currentIndex() == 0);
    bool authed = isSpotify ? SpotifyManager::instance().isAuthenticated()
                            : TidalManager::instance().isAuthenticated();
    m_authStatus->setText(authed ? tr("Status: Connected") : tr("Status: Not logged in (click Keys... to configure Client ID)"));
    m_authStatus->setStyleSheet(authed ? "color: #00cc44;" : "color: #aaa;");
    m_loginBtn->setText(authed ? tr("Logout") : tr("Login"));
}

void StreamingBrowser::onLoginClicked()
{
    if (m_serviceCombo->currentIndex() == 0) {
        if (SpotifyManager::instance().isAuthenticated()) {
            SpotifyManager::instance().auth()->clearToken();
            updateAuthStatus();
        } else {
            SpotifyManager::instance().auth()->authenticate();
        }
    } else {
        if (TidalManager::instance().isAuthenticated()) {
            TidalManager::instance().logout();
        } else {
            TidalManager::instance().authenticate();
        }
    }
}

void StreamingBrowser::onSearchClicked()
{
    QString q = m_searchEdit->text().trimmed();
    if (q.isEmpty()) return;

    if (m_serviceCombo->currentIndex() == 0) {
        if (!SpotifyManager::instance().isAuthenticated()) {
            QMessageBox::information(this, tr("Spotify"), tr("Please login to Spotify first."));
            return;
        }
        SpotifyManager::instance().search()->search(q, 25, 0);
    } else {
        if (!TidalManager::instance().isAuthenticated()) {
            QMessageBox::information(this, tr("Tidal"), tr("Please login to Tidal first."));
            return;
        }
        TidalManager::instance().search(q, 25, 0);
    }
}

void StreamingBrowser::onResultDoubleClicked(const QModelIndex&)
{
    loadSelectedRowToDeck(m_nextAutoDeck);
    m_nextAutoDeck = (m_nextAutoDeck % 4) + 1;
}

void StreamingBrowser::loadSelectedRowToDeck(int deck)
{
    QModelIndexList sel = m_resultsTable->selectionModel()->selectedRows();
    if (sel.isEmpty()) return;

    m_pendingDeckLoad = deck;
    QModelIndex idx = sel.first();
    QString service = idx.data(Qt::UserRole).toString();
    QString idOrUri = idx.data(Qt::UserRole + 1).toString();
    QString previewUrl = idx.data(Qt::UserRole + 2).toString();
    QString title = idx.data(Qt::UserRole + 3).toString();
    m_pendingDeckByTitle.insert(title, deck);

    if (service == "spotify") {
        if (!previewUrl.isEmpty()) {
            SpotifyManager::instance().playback()->playPreviewUrl(previewUrl, title);
        } else {
            SpotifyManager::instance().playback()->play(idOrUri);
        }
    } else if (service == "tidal") {
        TidalManager::instance().play(idOrUri, title);
    }
}
