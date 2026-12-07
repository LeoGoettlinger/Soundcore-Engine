#include "EffectsPanel.h"
#include "MixxxIntegration.h"
#include <QComboBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QDebug>
#include <algorithm>

EffectRackWidget::EffectRackWidget(int deckNumber, MixxxIntegration* mixxx, QWidget* parent)
    : QWidget(parent), m_deckNumber(deckNumber), m_mixxx(mixxx)
{
    setupUi();
    if (m_mixxx) {
        connect(m_mixxx, &MixxxIntegration::deckEffectChanged, this, [this](int deck, int slot, const QString& name, bool enabled) {
            if (deck != m_deckNumber || !m_effectCombos.contains(slot)) return;
            auto* combo = m_effectCombos[slot];
            auto* toggle = m_effectToggles[slot];
            const QSignalBlocker comboBlocker(combo), toggleBlocker(toggle);
            combo->setCurrentIndex(std::max(0, combo->findData(name)));
            toggle->setEnabled(!name.isEmpty());
            toggle->setChecked(enabled);
        });
        connect(m_mixxx, &MixxxIntegration::deckEffectParameterChanged, this,
                [this](int deck, int slot, const QString& parameter, float value) {
            if (deck != m_deckNumber || !m_paramSliders.contains(slot)) return;
            auto* slider = m_paramSliders[slot].value(parameter, nullptr);
            if (!slider) return;
            const QSignalBlocker blocker(slider);
            slider->setValue(qRound(value * 100.0f));
        });
    }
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
        group->setObjectName(QString("effectSlot%1").arg(slot));
        auto* vLayout = new QVBoxLayout(group);
        vLayout->setContentsMargins(6, 8, 6, 6);
        vLayout->setSpacing(4);

        auto* hLayout = new QHBoxLayout();
        QComboBox* combo = new QComboBox(group);
        combo->setObjectName(QString("effectSelect%1").arg(slot));
        combo->addItem(tr("None"), "");
        QStringList effects = m_mixxx ? m_mixxx->availableEffects() : QStringList{};
        for (const QString& fx : effects) combo->addItem(fx, fx);
        if (m_mixxx) combo->setCurrentIndex(std::max(0, combo->findData(m_mixxx->effectName(m_deckNumber, slot))));
        else combo->setEnabled(false);
        m_effectCombos[slot] = combo;
        hLayout->addWidget(combo, 1);

        auto* toggle = new QPushButton(tr("ON"), group);
        toggle->setObjectName(QString("effectToggle%1").arg(slot));
        toggle->setCheckable(true);
        toggle->setEnabled(m_mixxx && !m_mixxx->effectName(m_deckNumber, slot).isEmpty());
        toggle->setChecked(m_mixxx && m_mixxx->isEffectEnabled(m_deckNumber, slot));
        toggle->setToolTip(tr("Enable or bypass this effect"));
        m_effectToggles[slot] = toggle;
        hLayout->addWidget(toggle);
        vLayout->addLayout(hLayout);

        connect(toggle, &QPushButton::toggled, this, [this, slot](bool checked) {
            if (m_mixxx) m_mixxx->setEffectBypass(m_deckNumber, slot, !checked);
            emit effectEnabledChanged(slot, checked);
        });
        connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, slot, combo, toggle](int idx) {
            const QString effectName = combo->itemData(idx).toString();
            if (!m_mixxx || !m_mixxx->enableEffect(m_deckNumber, slot, effectName)) {
                const QSignalBlocker blocker(combo);
                combo->setCurrentIndex(m_mixxx ? std::max(0, combo->findData(m_mixxx->effectName(m_deckNumber, slot))) : 0);
                return;
            }
            const bool hasFx = !effectName.isEmpty();
            // The engine signal also synchronizes this state without causing
            // another bypass request; this covers standalone rack widgets too.
            const QSignalBlocker blocker(toggle);
            toggle->setEnabled(hasFx);
            toggle->setChecked(hasFx);
            emit effectEnabledChanged(slot, hasFx);
        });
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
            slider->setObjectName(QString("effect%1%2").arg(slot).arg(param));
            slider->setValue(m_mixxx ? qRound(m_mixxx->effectParameter(m_deckNumber, slot, param) * 100.0f)
                                     : (param == "Feedback" ? 40 : 50));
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
