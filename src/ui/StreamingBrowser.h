#pragma once

#include <QWidget>
#include <QComboBox>
#include <QLineEdit>
#include <QPushButton>
#include <QLabel>
#include <QTableView>
#include <QStandardItemModel>
#include <QHash>

class MixxxIntegration;

class StreamingBrowser : public QWidget
{
    Q_OBJECT
public:
    explicit StreamingBrowser(MixxxIntegration* mixxx, QWidget* parent = nullptr);
    ~StreamingBrowser() override = default;

signals:
    void openStreamingSettingsRequested();
    void statusMessage(const QString& msg);

private slots:
    void onServiceChanged(int index);
    void onLoginClicked();
    void onSearchClicked();
    void onResultDoubleClicked(const QModelIndex& index);
    void updateAuthStatus();

private:
    void setupUi();
    void loadSelectedRowToDeck(int deck);
    void finishDeckRequest(const QString& path, const QString& title, const QString& requestId, const QString& service);
    void forgetDeckRequest(const QString& requestId);

    MixxxIntegration* m_mixxx = nullptr;
    QComboBox* m_serviceCombo = nullptr;
    QLabel* m_authStatus = nullptr;
    QPushButton* m_loginBtn = nullptr;
    QPushButton* m_settingsBtn = nullptr;
    QComboBox* m_deviceCombo = nullptr;
    QPushButton* m_refreshDevicesBtn = nullptr;
    QLineEdit* m_searchEdit = nullptr;
    QPushButton* m_searchBtn = nullptr;
    QTableView* m_resultsTable = nullptr;
    QStandardItemModel* m_model = nullptr;
    int m_nextAutoDeck = 1;
    // One current request per deck; an older completion must not replace it.
    QHash<int, QString> m_pendingRequests;
};
