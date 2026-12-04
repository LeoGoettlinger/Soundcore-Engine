#include "LibraryBrowser.h"
#include "MixxxIntegration.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QSortFilterProxyModel>
#include <QMenu>
#include <QAction>
#include <QFileDialog>
#include <QStandardPaths>
#include <QDebug>
#include <QSplitter>
#include <QDateTime>

LibraryBrowser::LibraryBrowser(MixxxIntegration* mixxx, QWidget* parent)
    : QWidget(parent), m_mixxx(mixxx)
{
    setupUi();
    populateCrates();
}

LibraryBrowser::~LibraryBrowser() = default;

void LibraryBrowser::setupUi()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);

    // Search
    m_searchBox = new QLineEdit();
    m_searchBox->setPlaceholderText(tr("Search..."));
    m_searchBox->setClearButtonEnabled(true);
    connect(m_searchBox, &QLineEdit::textChanged, this, &LibraryBrowser::onSearchTextChanged);
    layout->addWidget(m_searchBox);

    // Splitter for crates and tracks
    auto* splitter = new QSplitter(Qt::Vertical);
    layout->addWidget(splitter, 1);

    // Crates tree
    m_crateTree = new QTreeView();
    m_crateTree->setHeaderHidden(true);
    m_crateTree->setAlternatingRowColors(true);
    m_crateTree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_crateTree, &QTreeView::customContextMenuRequested, this, [this](const QPoint& pos) {
        QModelIndex index = m_crateTree->indexAt(pos);
        if (index.isValid()) {
            QMenu menu;
            menu.addAction(tr("Load to Deck 1"), this, [this, index]() { emit addToDeckRequested(1, ""); });
            menu.addAction(tr("Load to Deck 2"), this, [this, index]() { emit addToDeckRequested(2, ""); });
            menu.addAction(tr("Load to Deck 3"), this, [this, index]() { emit addToDeckRequested(3, ""); });
            menu.addAction(tr("Load to Deck 4"), this, [this, index]() { emit addToDeckRequested(4, ""); });
            menu.addSeparator();
            menu.addAction(tr("Add to Playlist"), this, [](){});
            menu.addAction(tr("Remove from Crate"), this, [](){});
            menu.exec(m_crateTree->viewport()->mapToGlobal(pos));
        }
    });
    connect(m_crateTree->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &LibraryBrowser::onCrateSelectionChanged);

    m_crateModel = new QStandardItemModel();
    m_crateModel->setHorizontalHeaderLabels({tr("Library")});
    m_crateTree->setModel(m_crateModel);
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
            QMenu menu;
            menu.addAction(tr("Load to Deck 1"), this, [this, index]() {
                QString path = m_trackFilter->mapToSource(index).data(Qt::UserRole).toString();
                emit addToDeckRequested(1, path);
            });
            menu.addAction(tr("Load to Deck 2"), this, [this, index]() {
                QString path = m_trackFilter->mapToSource(index).data(Qt::UserRole).toString();
                emit addToDeckRequested(2, path);
            });
            menu.addAction(tr("Load to Deck 3"), this, [this, index]() {
                QString path = m_trackFilter->mapToSource(index).data(Qt::UserRole).toString();
                emit addToDeckRequested(3, path);
            });
            menu.addAction(tr("Load to Deck 4"), this, [this, index]() {
                QString path = m_trackFilter->mapToSource(index).data(Qt::UserRole).toString();
                emit addToDeckRequested(4, path);
            });
            menu.addSeparator();
            menu.addAction(tr("Play"), this, [this, index]() {
                QString path = m_trackFilter->mapToSource(index).data(Qt::UserRole).toString();
                emit trackSelected(path);
            });
            menu.addAction(tr("Add to Playlist"), this, [](){});
            menu.addAction(tr("Edit Tags"), this, [](){});
            menu.addAction(tr("Analyze BPM/Key"), this, [](){});
            menu.exec(m_trackTable->viewport()->mapToGlobal(pos));
        }
    });
    connect(m_trackTable, &QTableView::doubleClicked, this, &LibraryBrowser::onTrackDoubleClicked);

    m_trackModel = new QStandardItemModel();
    m_trackModel->setHorizontalHeaderLabels({tr("Title"), tr("Artist"), tr("Album"), tr("BPM"), tr("Key"), tr("Duration"), tr("Added")});
    m_trackTable->setModel(m_trackModel);

    m_trackFilter = new QSortFilterProxyModel(this);
    m_trackFilter->setSourceModel(m_trackModel);
    m_trackFilter->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_trackFilter->setFilterKeyColumn(-1); // Search all columns
    m_trackTable->setModel(m_trackFilter);

    splitter->addWidget(m_trackTable);
    splitter->setSizes({200, 400});
}

void LibraryBrowser::populateCrates()
{
    m_crateModel->clear();
    m_crateModel->setHorizontalHeaderLabels({tr("Library")});

    auto* root = m_crateModel->invisibleRootItem();

    // Main categories
    QStringList categories = {tr("Tracks"), tr("Playlists"), tr("Crates"), tr("History"), tr("Recordings")};
    for (const QString& cat : categories) {
        auto* item = new QStandardItem(cat);
        item->setEditable(false);
        item->setData(cat, Qt::UserRole);
        root->appendRow(item);
    }

    // Expand first item
    m_crateTree->expand(m_crateModel->index(0, 0));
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
    m_trackModel->setHorizontalHeaderLabels({tr("Title"), tr("Artist"), tr("Album"), tr("BPM"), tr("Key"), tr("Duration"), tr("Added")});

    // In real implementation, query Mixxx library database
    // For now, generate dummy data based on crate
    int trackCount = 20;
    if (crateName == tr("Recordings")) trackCount = 5;

    for (int i = 0; i < trackCount; ++i) {
        QString title = QString("%1 Track %2").arg(crateName).arg(i + 1);
        QString artist = QString("Artist %1").arg((i % 5) + 1);
        QString album = QString("Album %1").arg((i / 5) + 1);
        double bpm = 120.0 + (i * 3.7);
        QString key = QString("%1%2").arg("ABCDEFG"[i % 7]).arg(i % 2 == 0 ? "m" : "");
        int durationSec = 180 + (i * 15);
        QString duration = QString("%1:%2").arg(durationSec / 60).arg(durationSec % 60, 2, 10, QChar('0'));

        QList<QStandardItem*> row;
        row << new QStandardItem(title);
        row << new QStandardItem(artist);
        row << new QStandardItem(album);
        row << new QStandardItem(QString::number(bpm, 'f', 1));
        row << new QStandardItem(key);
        row << new QStandardItem(duration);
        row << new QStandardItem(QDateTime::currentDateTime().addDays(-i).toString("yyyy-MM-dd"));

        QString filePath = QString("/music/%1/%2.mp3").arg(crateName, title);
        for (auto* item : row) {
            item->setEditable(false);
            item->setData(filePath, Qt::UserRole);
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
    populateCrates();
    populateTracks(m_currentCrate);
}