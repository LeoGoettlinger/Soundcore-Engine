#pragma once

#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QComboBox>

class MixcastPanel : public QDialog
{
    Q_OBJECT
public:
    explicit MixcastPanel(QWidget* parent = nullptr);
    ~MixcastPanel() override = default;

private slots:
    void refreshStatus();

private:
    void setupUi();

    QLabel* m_statusLabel = nullptr;
    QComboBox* m_presetCombo = nullptr;
    QPushButton* m_mutes[4] = {nullptr};
    QSlider* m_gains[4] = {nullptr};
};
