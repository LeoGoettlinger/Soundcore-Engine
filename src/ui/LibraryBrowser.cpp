#include "LibraryBrowser.h"
#include "MixxxIntegration.h"
#include "core/settings/SettingsManager.h"
#include <QDateTime>
#include <QDebug>
#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMenu>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QStandardPaths>
#include <QVBoxLayout>

LibraryBrowser::LibraryBrowser(MixxxIntegration* mixxx, QWidget* parent)
    : QWidget(parent), m_mixxx(mixxx)
{
    setupUi();
    populateCrates();
    populateTracks(tr("All Tracks"));

    if (m_mixxx) {
        connect(m_mixxx, &MixxxIntegration::libraryUpdated, this, &LibraryBrowser::refreshLibrary);
    }
}

LibraryBrowser::~LibraryBrowser() = default;

void LibraryBrowser::setupUi()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);

    // Search + Add Folder / Rescan buttons
    auto* topBar = new QHBoxLayout();
    m_searchBox = new QLineEdit();
    m_searchBox->setPlaceholderText(tr("Search local library..."));
    m_searchBox->setClearButtonEnabled(true);
    connect(m_searchBox, &QLineEdit::textChanged, this, &LibraryBrowser::onSearchTextChanged);
    topBar->addWidget(m_searchBox, 1);

    auto* addFolderBtn = new QPushButton(tr("+Folder"), this);
    addFolderBtn->setToolTip(tr("Add music folder and scan"));
    connect(addFolderBtn, &QPushButton::clicked, this, [this]() {
        QString dir = QFileDialog::getExistingDirectory(this, tr("Add Music Folder"),
            QStandardPaths::writableLocation(QStandardPaths::MusicLocation));
        if (!dir.isEmpty()) {
            auto& sm = SettingsManager::instance();
            QStringList paths = sm.musicLibraryPaths();
            if (!paths.contains(dir)) {
                paths << dir;
                sm.setMusicLibraryPaths(paths);
                sm.save();
            }
            if (m_mixxx) {
                m_mixxx->scanLibrary(paths);
            }
        }
    });
    topBar->addWidget(addFolderBtn);
    layout->addLayout(topBar);

    auto* splitter = new QSplitter(Qt::Vertical);
    layout->addWidget(splitter, 1);

    // Crates tree
    m_crateTree = new QTreeView();
    m_crateTree->setHeaderHidden(true);
    m_crateTree->setAlternatingRowColors(true);

    m_crateModel = new QStandardItemModel();
    m_crateModel->setHorizontalHeaderLabels({tr("Library")});
    m_crateTree->setModel(m_crateModel);
    connect(m_crateTree->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &LibraryBrowser::onCrateSelectionChanged);
    splitter->addWidget(m_crateTree);

    // Track table
    m_trackTable = new QTableView();
    m_trackTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_trackTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_trackTable->setAlternatingRowColors(true);
    m_trackTable->setSortingEnabled(true);
    m_trackTable->horizontalHeader()->setStretchLastSection(true);
    m_trackTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_trackTable->verticalHeader()->setVisible(false);
    m_trackTable->setShowGrid(false);
    m_trackTable->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_trackTable, &QTableView::customContextMenuRequested, this, [this](const QPoint& pos) {
        QModelIndex index = m_trackTable->indexAt(pos);
        if (index.isValid()) {
            QString path = m_trackFilter->mapToSource(index).data(Qt::UserRole).toString();
            QMenu menu;
            for (int d = 1; d <= 4; ++d) {
                menu.addAction(tr("Load to Deck %1").arg(d), this, [this, d, path]() {
                    emit addToDeckRequested(d, path);
                });
            }
            menu.exec(m_trackTable->viewport()->mapToGlobal(pos));
        }
    });
    connect(m_trackTable, &QTableView::doubleClicked, this, &LibraryBrowser::onTrackDoubleClicked);

    m_trackModel = new QStandardItemModel();
    m_trackModel->setHorizontalHeaderLabels({tr("Title"), tr("Artist"), tr("Album"), tr("Duration")});

    m_trackFilter = new QSortFilterProxyModel(this);
    m_trackFilter->setSourceModel(m_trackModel);
    m_trackFilter->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_trackFilter->setFilterKeyColumn(-1);
    m_trackTable->setModel(m_trackFilter);

    splitter->addWidget(m_trackTable);
    splitter->setSizes({140, 420});
}

void LibraryBrowser::populateCrates()
{
    m_crateModel->clear();
    m_crateModel->setHorizontalHeaderLabels({tr("Library")});
    auto* root = m_crateModel->invisibleRootItem();

    QStringList categories = m_mixxx ? m_mixxx->getCrates()
                                     : QStringList{tr("All Tracks"), tr("Recently Added"), tr("Recordings")};
    for (const QString& cat : categories) {
        auto* item = new QStandardItem(cat);
        item->setEditable(false);
        item->setData(cat, Qt::UserRole);
        root->appendRow(item);
    }
}

void LibraryBrowser::onCrateSelectionChanged(const QItemSelection& selected, const QItemSelection&)
{
    if (selected.indexes().isEmpty())
        return;

    QModelIndex index = selected.indexes().first();
    m_currentCrate = index.data(Qt::DisplayRole).toString();
    populateTracks(m_currentCrate);
}

void LibraryBrowser::populateTracks(const QString& crateName)
{
    m_trackModel->clear();
    m_trackModel->setHorizontalHeaderLabels({tr("Title"), tr("Artist"), tr("Album"), tr("Duration")});

    if (!m_mixxx) return;
    const auto tracks = m_mixxx->libraryTracks();
    QHash<QString, MixxxIntegration::LibraryTrack> byPath;
    for (const auto& t : tracks) {
        byPath.insert(t.filePath, t);
    }

    const QStringList orderedPaths = m_mixxx->getPlaylistTracks(crateName);
    for (const QString& path : orderedPaths) {
        auto it = byPath.constFind(path);
        if (it == byPath.constEnd()) continue;
        const auto& t = it.value();
        int sec = static_cast<int>(t.durationSeconds);
        QString dur = QString("%1:%2").arg(sec / 60).arg(sec % 60, 2, 10, QChar('0'));

        QList<QStandardItem*> row;
        row << new QStandardItem(t.title)
            << new QStandardItem(t.artist)
            << new QStandardItem(t.album)
            << new QStandardItem(dur);
        for (auto* item : row) {
            item->setEditable(false);
            item->setData(t.filePath, Qt::UserRole);
        }
        m_trackModel->appendRow(row);
    }
}

void LibraryBrowser::onTrackDoubleClicked(const QModelIndex& index)
{
    QModelIndex sourceIndex = m_trackFilter->mapToSource(index);
    QString filePath = sourceIndex.data(Qt::UserRole).toString();
    if (!filePath.isEmpty()) {
        emit trackDoubleClicked(filePath);
    }
}

void LibraryBrowser::search(const QString& query)
{
    m_searchBox->setText(query);
    applySearchFilter(query);
}

void LibraryBrowser::onSearchTextChanged(const QString& text)
{
    applySearchFilter(text);
}

void LibraryBrowser::applySearchFilter(const QString& filter)
{
    m_trackFilter->setFilterFixedString(filter);
}

void LibraryBrowser::refreshLibrary()
{
    populateTracks(m_currentCrate);
}
