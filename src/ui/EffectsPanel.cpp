#include "EffectsPanel.h"
#include "MixxxIntegration.h"
#include <QComboBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QDebug>

EffectRackWidget::EffectRackWidget(int deckNumber, MixxxIntegration* mixxx, QWidget* parent)
    : QWidget(parent), m_deckNumber(deckNumber), m_mixxx(mixxx)
{
    setupUi();
}

EffectRackWidget::~EffectRackWidget() = default;

void EffectRackWidget::setupUi()
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(2, 2, 2, 2);
    outer->setSpacing(4);

    QLabel* label = new QLabel(tr("Deck %1 Effects").arg(m_deckNumber));
    label->setStyleSheet("font-weight: bold;");
    outer->addWidget(label);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet("QScrollArea { border: none; background: transparent; }");

    auto* container = new QWidget();
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(6);

    for (int slot = 1; slot <= 4; ++slot) {
        auto* group = new QGroupBox(tr("Slot %1").arg(slot), container);
        group->setCheckable(true);
        group->setChecked(false);
        connect(group, &QGroupBox::toggled, this, [this, slot](bool checked) {
            if (m_mixxx) {
                m_mixxx->setEffectBypass(m_deckNumber, slot, !checked);
            }
            emit effectEnabledChanged(slot, checked);
        });

        auto* vLayout = new QVBoxLayout(group);
        vLayout->setContentsMargins(6, 8, 6, 6);
        vLayout->setSpacing(4);

        auto* hLayout = new QHBoxLayout();
        QComboBox* combo = new QComboBox(group);
        combo->addItem(tr("None"), "");
        QStringList effects = m_mixxx ? m_mixxx->availableEffects()
                                      : QStringList{"Filter", "Flanger", "Phaser", "Reverb", "Delay", "Bitcrusher", "Distortion"};
        for (const QString& fx : effects) {
            combo->addItem(fx, fx);
        }
        connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, slot, combo, group](int idx) {
            QString effectName = combo->itemData(idx).toString();
            bool hasFx = !effectName.isEmpty();
            if (m_mixxx) {
                m_mixxx->enableEffect(m_deckNumber, slot, effectName);
            }
            group->blockSignals(true);
            group->setChecked(hasFx);
            group->blockSignals(false);
            if (m_mixxx) {
                m_mixxx->setEffectBypass(m_deckNumber, slot, !hasFx);
            }
            emit effectEnabledChanged(slot, hasFx);
        });
        hLayout->addWidget(combo, 1);
        vLayout->addLayout(hLayout);

        QStringList paramNames = {"Mix", "Depth", "Rate", "Feedback"};
        auto* paramRow = new QHBoxLayout();
        paramRow->setSpacing(4);
        for (const QString& param : paramNames) {
            auto* col = new QVBoxLayout();
            col->setSpacing(1);
            auto* lbl = new QLabel(param.left(4), group);
            lbl->setAlignment(Qt::AlignHCenter);
            lbl->setStyleSheet("font-size: 9px; color: #aaa;");
            col->addWidget(lbl);

            QSlider* slider = new QSlider(Qt::Horizontal, group);
            slider->setRange(0, 100);
            slider->setValue(50);
            slider->setToolTip(param);
            connect(slider, &QSlider::valueChanged, this, [this, slot, param](int value) {
                float fval = value / 100.0f;
                if (m_mixxx) m_mixxx->setEffectParameter(m_deckNumber, slot, param, fval);
                emit effectParameterChanged(slot, param, fval);
            });
            m_paramSliders[slot][param] = slider;
            col->addWidget(slider);
            paramRow->addLayout(col);
        }
        vLayout->addLayout(paramRow);

        m_slotWidgets[slot] = group;
        layout->addWidget(group);
    }

    layout->addStretch();
    scroll->setWidget(container);
    outer->addWidget(scroll, 1);
}

void EffectRackWidget::createEffectSlot(int) {}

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

    for (int i = 0; i < 4; ++i) {
        m_deckRacks[i] = new EffectRackWidget(i + 1, m_mixxx);
        m_tabWidget->addTab(m_deckRacks[i], tr("Deck %1").arg(i + 1));
    }

    // Master utility tab
    m_masterEffects = new QWidget();
    auto* masterLayout = new QVBoxLayout(m_masterEffects);
    masterLayout->addWidget(new QLabel(tr("Master Quick Controls")));

    auto* eqResetBtn = new QPushButton(tr("Reset All Deck EQs & Filters"), m_masterEffects);
    connect(eqResetBtn, &QPushButton::clicked, this, [this]() {
        if (!m_mixxx) return;
        for (int d = 1; d <= 4; ++d) {
            m_mixxx->setEq(d, 1.0f, 1.0f, 1.0f);
            m_mixxx->setFilter(d, 20000.0f, 0.0f);
        }
    });
    masterLayout->addWidget(eqResetBtn);

    auto* centerCfBtn = new QPushButton(tr("Center Crossfader"), m_masterEffects);
    connect(centerCfBtn, &QPushButton::clicked, this, [this]() {
        if (m_mixxx) m_mixxx->setCrossfader(0.0f);
    });
    masterLayout->addWidget(centerCfBtn);
    masterLayout->addStretch();
    m_tabWidget->addTab(m_masterEffects, tr("Master"));
}
