#pragma once

#include <QWidget>
#include <QTreeView>
#include <QTableView>
#include <QStandardItemModel>
#include <QLineEdit>
#include <QVBoxLayout>
#include <QCompleter>
#include <QSortFilterProxyModel>
#include <QItemSelection>

class MixxxIntegration;

class LibraryBrowser : public QWidget
{
    Q_OBJECT
public:
    explicit LibraryBrowser(MixxxIntegration* mixxx, QWidget* parent = nullptr);
    ~LibraryBrowser() override;

    void search(const QString& query);
    void refreshLibrary();

signals:
    void trackSelected(const QString& filePath);
    void trackDoubleClicked(const QString& filePath);
    void addToDeckRequested(int deck, const QString& filePath);

private slots:
    void onTrackDoubleClicked(const QModelIndex& index);
    void onCrateSelectionChanged(const QItemSelection& selected, const QItemSelection& deselected);
    void onSearchTextChanged(const QString& text);

private:
    void setupUi();
    void populateCrates();
    void populateTracks(const QString& crateName);
    void applySearchFilter(const QString& filter);

    MixxxIntegration* m_mixxx = nullptr;

    QLineEdit* m_searchBox = nullptr;
    QTreeView* m_crateTree = nullptr;
    QTableView* m_trackTable = nullptr;
    QStandardItemModel* m_crateModel = nullptr;
    QStandardItemModel* m_trackModel = nullptr;
    QSortFilterProxyModel* m_trackFilter = nullptr;

    QString m_currentCrate = "All Tracks";
};