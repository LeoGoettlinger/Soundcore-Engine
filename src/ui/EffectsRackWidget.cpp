#include "EffectsRackWidget.h"
#include <QComboBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QVBoxLayout>
#include <QVariant>
#include <memory>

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

    QLabel* label = new QLabel(tr("Recording Effects Rack"));
    label->setStyleSheet("font-weight: bold; font-size: 13px; padding: 4px;");
    mainLayout->addWidget(label);

    auto* scrollArea = new QScrollArea();
    scrollArea->setWidgetResizable(true);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setStyleSheet("QScrollArea { border: none; background: transparent; }");

    auto* container = new QWidget();
    m_layout = new QVBoxLayout(container);
    m_layout->setContentsMargins(4, 4, 4, 4);
    m_layout->setSpacing(6);
    m_layout->addStretch();

    scrollArea->setWidget(container);
    mainLayout->addWidget(scrollArea, 1);

    QPushButton* addBtn = new QPushButton(tr("+ Add Effect Slot"));
    connect(addBtn, &QPushButton::clicked, this, [this]() { addEffectSlot(0); });
    mainLayout->addWidget(addBtn);

    addEffectSlot(0);
}

void EffectsRackWidget::addEffectSlot(int track)
{
    int newTrack = track >= 0 ? track : 0;
    int slot = m_trackSlots[newTrack].size() + 1;
    createEffectSlot(newTrack, slot);
}

void EffectsRackWidget::rebuildParameterUi(QWidget* paramArea, const QString& effectId, QMap<QString, QVariant>* paramsOut)
{
    if (!paramArea || !paramsOut) return;
    if (QLayout* old = paramArea->layout()) {
        QLayoutItem* item;
        while ((item = old->takeAt(0)) != nullptr) {
            delete item->widget();
            delete item;
        }
        delete old;
    }
    paramsOut->clear();

    auto* v = new QVBoxLayout(paramArea);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);

    auto addSlider = [&](const QString& label, const QString& key, int min, int max, int def, double scale) {
        auto* row = new QHBoxLayout();
        auto* lbl = new QLabel(label, paramArea);
        lbl->setFixedWidth(72);
        lbl->setStyleSheet("font-size: 11px; color: #ccc;");
        auto* valLbl = new QLabel(QString::number(def * scale, 'f', 2), paramArea);
        valLbl->setFixedWidth(44);
        valLbl->setStyleSheet("font-size: 10px; color: #aaa;");

        auto* slider = new QSlider(Qt::Horizontal, paramArea);
        slider->setRange(min, max);
        slider->setValue(def);
        (*paramsOut)[key] = def * scale;
        connect(slider, &QSlider::valueChanged, paramArea, [paramsOut, key, scale, valLbl](int val) {
            double scaled = val * scale;
            (*paramsOut)[key] = scaled;
            valLbl->setText(QString::number(scaled, 'f', 2));
        });
        row->addWidget(lbl);
        row->addWidget(slider, 1);
        row->addWidget(valLbl);
        v->addLayout(row);
    };

    if (effectId == "Normalize") {
        addSlider("Target", "target", 10, 100, 95, 0.01);
    } else if (effectId == "Amplify") {
        addSlider("Gain", "gain", 10, 300, 150, 0.01);
    } else if (effectId == "Low Pass Filter") {
        addSlider("Cutoff Hz", "frequency", 80, 16000, 1200, 1.0);
    } else if (effectId == "High Pass Filter") {
        addSlider("Cutoff Hz", "frequency", 40, 4000, 200, 1.0);
    } else if (effectId == "Delay" || effectId == "Reverb") {
        addSlider("Delay s", "delaySec", 2, 100, effectId == "Delay" ? 25 : 6, 0.01);
        addSlider("Feedback", "feedback", 0, 85, 35, 0.01);
        addSlider("Mix", "mix", 0, 100, 40, 0.01);
    } else if (effectId == "Compressor") {
        addSlider("Thresh", "threshold", 5, 95, 40, 0.01);
        addSlider("Ratio", "ratio", 10, 120, 40, 0.1);
    } else if (effectId == "Distortion") {
        addSlider("Drive", "drive", 10, 150, 40, 0.1);
    } else if (effectId == "Bitcrusher") {
        addSlider("Bits", "bits", 2, 12, 6, 1.0);
    } else if (effectId == "Noise Reduction") {
        addSlider("Thresh", "threshold", 1, 20, 2, 0.01);
    } else {
        auto* info = new QLabel(tr("Select an effect above to configure and apply."), paramArea);
        info->setWordWrap(true);
        info->setStyleSheet("color: #888; font-size: 11px;");
        v->addWidget(info);
    }
}

void EffectsRackWidget::createEffectSlot(int track, int slot)
{
    auto* group = new QGroupBox(tr("Effect Slot %1").arg(slot));
    auto* vLayout = new QVBoxLayout(group);
    auto params = std::make_shared<QMap<QString, QVariant>>();

    auto* hLayout = new QHBoxLayout();
    QComboBox* combo = new QComboBox();
    combo->addItem(tr("Select Effect..."), "");
    for (const QString& fx : QStringList{"Normalize", "Amplify", "Fade In", "Fade Out",
                                         "Low Pass Filter", "High Pass Filter",
                                         "Delay", "Reverb", "Compressor",
                                         "Distortion", "Bitcrusher", "Noise Reduction"}) {
        combo->addItem(fx, fx);
    }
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

    auto* paramArea = new QWidget();
    rebuildParameterUi(paramArea, "", params.get());
    vLayout->addWidget(paramArea);

    auto* applyBtn = new QPushButton(tr("Apply to Selected Track"), group);
    applyBtn->setEnabled(false);
    vLayout->addWidget(applyBtn);

    connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, track, slot, combo, paramArea, params, applyBtn](int idx) {
        QString effectName = combo->itemData(idx).toString();
        rebuildParameterUi(paramArea, effectName, params.get());
        applyBtn->setEnabled(!effectName.isEmpty());
        if (!effectName.isEmpty()) {
            emit effectAdded(track, slot, effectName);
        }
    });

    connect(applyBtn, &QPushButton::clicked, this, [this, track, combo, params]() {
        QString effectName = combo->currentData().toString();
        if (!effectName.isEmpty()) {
            emit effectApplied(track, effectName, *params);
        }
    });

    m_trackSlots[track].append(group);
    m_layout->insertWidget(m_layout->count() - 1, group);
}
