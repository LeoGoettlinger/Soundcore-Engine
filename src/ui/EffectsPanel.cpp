#include "EffectsPanel.h"
#include "MixxxIntegration.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QComboBox>
#include <QSlider>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QDebug>

EffectRackWidget::EffectRackWidget(int deckNumber, MixxxIntegration* mixxx, QWidget* parent)
    : QWidget(parent), m_deckNumber(deckNumber), m_mixxx(mixxx)
{
    setupUi();
}

EffectRackWidget::~EffectRackWidget() = default;

void EffectRackWidget::setupUi()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    QLabel* label = new QLabel(tr("Deck %1 Effects").arg(m_deckNumber));
    label->setStyleSheet("font-weight: bold;");
    layout->addWidget(label);

    // 4 effect slots
    for (int slot = 1; slot <= 4; ++slot) {
        createEffectSlot(slot);
    }

    layout->addStretch();
}

void EffectRackWidget::createEffectSlot(int slot)
{
    auto* group = new QGroupBox(tr("Slot %1").arg(slot));
    group->setCheckable(true);
    group->setChecked(false);
    connect(group, &QGroupBox::toggled, this, [this, slot](bool checked) {
        emit effectEnabledChanged(slot, checked);
    });

    auto* vLayout = new QVBoxLayout(group);

    // Effect selector
    auto* hLayout = new QHBoxLayout();
    QLabel* slotLabel = new QLabel(tr("Effect:"));
    slotLabel->setFixedWidth(50);
    hLayout->addWidget(slotLabel);

    QComboBox* combo = new QComboBox();
    combo->addItem(tr("None"), "");
    QStringList effects = m_mixxx ? m_mixxx->availableEffects() : QStringList() << "Filter" << "Flanger" << "Phaser" << "Reverb" << "Delay";
    for (const QString& fx : effects) {
        combo->addItem(fx, fx);
    }
    connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, slot, combo](int idx) {
        QString effectName = combo->itemData(idx).toString();
        if (!effectName.isEmpty() && m_mixxx) {
            m_mixxx->enableEffect(m_deckNumber, slot, effectName);
        }
        emit effectEnabledChanged(slot, !effectName.isEmpty());
    });
    hLayout->addWidget(combo);
    vLayout->addLayout(hLayout);

    // Parameter controls (placeholder - would be populated based on selected effect)
    auto* paramLayout = new QHBoxLayout();
    QLabel* paramLabel = new QLabel(tr("Params:"));
    paramLabel->setFixedWidth(50);
    paramLayout->addWidget(paramLabel);

    // Generic parameter sliders
    QStringList paramNames = {"Mix", "Depth", "Rate", "Feedback"};
    for (const QString& param : paramNames) {
        QSlider* slider = new QSlider(Qt::Horizontal);
        slider->setRange(0, 100);
        slider->setValue(50);
        slider->setMaximumWidth(80);
        connect(slider, &QSlider::valueChanged, this, [this, slot, param](int value) {
            float fval = value / 100.0f;
            if (m_mixxx) m_mixxx->setEffectParameter(m_deckNumber, slot, param, fval);
            emit effectParameterChanged(slot, param, fval);
        });
        m_paramSliders[slot][param] = slider;
        paramLayout->addWidget(slider);
    }
    paramLayout->addStretch();
    vLayout->addLayout(paramLayout);

    m_slotWidgets[slot] = group;
    layout()->addWidget(group);
}

EffectsPanel::EffectsPanel(MixxxIntegration* mixxx, QWidget* parent)
    : QWidget(parent), m_mixxx(mixxx)
{
    setupUi();
}

EffectsPanel::~EffectsPanel() = default;

void EffectsPanel::setupUi()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    m_tabWidget = new QTabWidget();
    layout->addWidget(m_tabWidget);

    // Deck effect racks
    for (int i = 0; i < 4; ++i) {
        m_deckRacks[i] = new EffectRackWidget(i + 1, m_mixxx);
        m_tabWidget->addTab(m_deckRacks[i], tr("Deck %1").arg(i + 1));

        connect(m_deckRacks[i], &EffectRackWidget::effectEnabledChanged, this, [this, i](int slot, bool enabled) {
            // Forward to Mixxx
        });
        connect(m_deckRacks[i], &EffectRackWidget::effectParameterChanged, this, [this, i](int slot, const QString& param, float value) {
            // Forward to Mixxx
        });
    }

    // Master effects
    m_masterEffects = new QWidget();
    auto* masterLayout = new QVBoxLayout(m_masterEffects);
    masterLayout->addWidget(new QLabel(tr("Master Effects (Limited to 2 slots)")));
    masterLayout->addStretch();
    m_tabWidget->addTab(m_masterEffects, tr("Master"));
}