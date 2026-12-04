#include "EffectsRackWidget.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QComboBox>
#include <QSlider>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QDebug>
#include <QVariant>

EffectsRackWidget::EffectsRackWidget(QWidget* parent)
    : QWidget(parent)
{
    setupUi();
}

EffectsRackWidget::~EffectsRackWidget() = default;

void EffectsRackWidget::setupUi()
{
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);

    QLabel* label = new QLabel(tr("Effects Rack"));
    label->setStyleSheet("font-weight: bold; font-size: 13px; padding: 4px;");
    mainLayout->addWidget(label);

    auto* scrollArea = new QScrollArea();
    scrollArea->setWidgetResizable(true);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setStyleSheet("QScrollArea { border: none; background: transparent; }");

    auto* container = new QWidget();
    m_layout = new QVBoxLayout(container);
    m_layout->setContentsMargins(4, 4, 4, 4);
    m_layout->setSpacing(4);
    m_layout->addStretch();

    scrollArea->setWidget(container);
    mainLayout->addWidget(scrollArea, 1);

    // Add button
    QPushButton* addBtn = new QPushButton(tr("+ Add Effect Slot"));
    addBtn->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; padding: 8px; border-radius: 4px; }"
                          "QPushButton:hover { background: #3a3a3a; }");
    connect(addBtn, &QPushButton::clicked, this, [this]() { addEffectSlot(-1); });
    mainLayout->addWidget(addBtn);
}

void EffectsRackWidget::addEffectSlot(int track)
{
    int newTrack = track >= 0 ? track : 0; // Default to track 0 (master)
    int slot = m_trackSlots[newTrack].size() + 1;
    createEffectSlot(newTrack, slot);
}

void EffectsRackWidget::createEffectSlot(int track, int slot)
{
    auto* group = new QGroupBox(tr("Track %1 - Slot %2").arg(track + 1).arg(slot));
    group->setCheckable(true);
    group->setChecked(true);
    connect(group, &QGroupBox::toggled, this, [this, track, slot](bool checked) {
        emit effectBypassed(track, slot, !checked);
    });

    auto* vLayout = new QVBoxLayout(group);

    // Effect selector + remove button
    auto* hLayout = new QHBoxLayout();
    QComboBox* combo = new QComboBox();
    combo->addItem(tr("Select Effect"), "");
    combo->addItem("Equalizer (10-band)", "eq10");
    combo->addItem("Compressor", "compressor");
    combo->addItem("Limiter", "limiter");
    combo->addItem("Gate/Expander", "gate");
    combo->addItem("Reverb", "reverb");
    combo->addItem("Delay", "delay");
    combo->addItem("Chorus", "chorus");
    combo->addItem("Flanger", "flanger");
    combo->addItem("Phaser", "phaser");
    combo->addItem("Filter (HP/LP/BP)", "filter");
    combo->addItem("Distortion", "distortion");
    combo->addItem("Pitch Shift", "pitchshift");
    connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, track, slot, combo](int idx) {
        QString effectId = combo->itemData(idx).toString();
        if (!effectId.isEmpty()) {
            emit effectAdded(track, slot, effectId);
        }
    });
    hLayout->addWidget(combo, 1);

    QPushButton* removeBtn = new QPushButton("×");
    removeBtn->setFixedSize(24, 24);
    removeBtn->setStyleSheet("QPushButton { background: transparent; border: none; color: #888; font-size: 16px; }"
                             "QPushButton:hover { color: #ff4444; }");
    connect(removeBtn, &QPushButton::clicked, this, [this, track, slot, group]() {
        emit effectRemoved(track, slot);
        group->deleteLater();
    });
    hLayout->addWidget(removeBtn);

    vLayout->addLayout(hLayout);

    // Parameter area (placeholder - would be populated dynamically based on effect type)
    auto* paramArea = new QWidget();
    auto* paramLayout = new QHBoxLayout(paramArea);
    paramLayout->setContentsMargins(0, 0, 0, 0);

    QLabel* paramLabel = new QLabel(tr("No effect selected"));
    paramLabel->setStyleSheet("color: #888; font-size: 11px;");
    paramLayout->addWidget(paramLabel);
    paramLayout->addStretch();

    vLayout->addWidget(paramArea);

    // Store reference for parameter updates
    group->setProperty("track", track);
    group->setProperty("slot", slot);
    group->setProperty("combo", QVariant::fromValue(combo));
    group->setProperty("paramArea", QVariant::fromValue(paramArea));

    m_trackSlots[track].append(group);
    m_layout->insertWidget(m_layout->count() - 1, group); // Before stretch
}