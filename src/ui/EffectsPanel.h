#pragma once

#include <QWidget>
#include <QVBoxLayout>
#include <QScrollArea>
#include <QGroupBox>
#include <QComboBox>
#include <QSlider>
#include <QLabel>
#include <QPushButton>
#include <QMap>
#include <QVector>
#include <QTabWidget>

class MixxxIntegration;

class EffectRackWidget : public QWidget
{
    Q_OBJECT
public:
    explicit EffectRackWidget(int deckNumber, MixxxIntegration* mixxx, QWidget* parent = nullptr);
    ~EffectRackWidget() override;

signals:
    void effectEnabledChanged(int slot, bool enabled);
    void effectParameterChanged(int slot, const QString& param, float value);

private:
    void setupUi();
    void createEffectSlot(int slot);

    int m_deckNumber;
    MixxxIntegration* m_mixxx;
    QMap<int, QWidget*> m_slotWidgets;
    QMap<int, QComboBox*> m_effectCombos;
    QMap<int, QPushButton*> m_effectToggles;
    QMap<int, QMap<QString, QSlider*>> m_paramSliders;
};

class EffectsPanel : public QWidget
{
    Q_OBJECT
public:
    explicit EffectsPanel(MixxxIntegration* mixxx, QWidget* parent = nullptr);
    ~EffectsPanel() override;

private:
    void setupUi();

    MixxxIntegration* m_mixxx = nullptr;
    QTabWidget* m_tabWidget = nullptr;
    EffectRackWidget* m_deckRacks[4] = {nullptr};
    QWidget* m_masterEffects = nullptr;
};