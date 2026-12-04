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

class EffectsRackWidget : public QWidget
{
    Q_OBJECT
public:
    explicit EffectsRackWidget(QWidget* parent = nullptr);
    ~EffectsRackWidget() override;

    void addEffectSlot(int track = -1);

signals:
    void effectAdded(int track, int slot, const QString& effectName);
    void effectRemoved(int track, int slot);
    void effectBypassed(int track, int slot, bool bypassed);
    void parameterChanged(int track, int slot, const QString& param, float value);

private:
    void setupUi();
    void createEffectSlot(int track, int slot);

    QVBoxLayout* m_layout = nullptr;
    QMap<int, QVector<QWidget*>> m_trackSlots; // track -> list of slot widgets
};