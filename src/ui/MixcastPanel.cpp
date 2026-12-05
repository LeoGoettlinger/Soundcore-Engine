#include "MixcastPanel.h"
#include "hardware/mixcast4/Mixcast4HID.h"
#include "hardware/mixcast4/Mixcast4Manager.h"
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QVBoxLayout>

MixcastPanel::MixcastPanel(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("TASCAM Mixcast 4 Control Surface"));
    setMinimumSize(780, 480);
    setupUi();
    refreshStatus();

    auto& mgr = Mixcast4Manager::instance();
    connect(&mgr, &Mixcast4Manager::deviceConnected, this, &MixcastPanel::refreshStatus);
    connect(&mgr, &Mixcast4Manager::deviceDisconnected, this, &MixcastPanel::refreshStatus);
    connect(&mgr, &Mixcast4Manager::channelChanged, this, [this](int ch, const QString& param, const QVariant& val) {
        if (ch < 0 || ch >= 4) return;
        if (param == "gain" && m_gains[ch]) {
            m_gains[ch]->blockSignals(true);
            m_gains[ch]->setValue(static_cast<int>(val.toFloat() * 100.0f));
            m_gains[ch]->blockSignals(false);
        } else if (param == "mute" && m_mutes[ch]) {
            m_mutes[ch]->blockSignals(true);
            m_mutes[ch]->setChecked(val.toBool());
            m_mutes[ch]->blockSignals(false);
        }
    });
}

void MixcastPanel::setupUi()
{
    auto* mainLayout = new QVBoxLayout(this);

    auto* topRow = new QHBoxLayout();
    m_statusLabel = new QLabel(this);
    topRow->addWidget(m_statusLabel, 1);

    auto* rescanBtn = new QPushButton(tr("Scan Device"), this);
    connect(rescanBtn, &QPushButton::clicked, this, [this]() {
        Mixcast4Manager::instance().refreshDevices();
        refreshStatus();
    });
    topRow->addWidget(rescanBtn);
    mainLayout->addLayout(topRow);

    auto* bodyRow = new QHBoxLayout();

    // 4 Mic Strips (Gain, Pan, 3-band EQ, Mute)
    for (int ch = 0; ch < 4; ++ch) {
        auto* grp = new QGroupBox(tr("Mic %1").arg(ch + 1), this);
        auto* v = new QVBoxLayout(grp);

        auto* gainLbl = new QLabel(tr("Gain"), grp);
        gainLbl->setAlignment(Qt::AlignHCenter);
        v->addWidget(gainLbl);

        m_gains[ch] = new QSlider(Qt::Vertical, grp);
        m_gains[ch]->setRange(0, 150);
        m_gains[ch]->setValue(100);
        connect(m_gains[ch], &QSlider::valueChanged, this, [ch](int val) {
            Mixcast4Manager::instance().setChannelStrip(ch, "gain", val / 100.0f);
        });
        v->addWidget(m_gains[ch], 1, Qt::AlignHCenter);

        auto* eqRow = new QHBoxLayout();
        for (const QString& key : {"eqHigh", "eqMid", "eqLow"}) {
            auto* eq = new QSlider(Qt::Vertical, grp);
            eq->setRange(0, 200);
            eq->setValue(100);
            eq->setFixedHeight(60);
            eq->setToolTip(key);
            connect(eq, &QSlider::valueChanged, this, [ch, key](int val) {
                Mixcast4Manager::instance().setChannelStrip(ch, key, val / 100.0f);
            });
            eqRow->addWidget(eq);
        }
        v->addLayout(eqRow);

        auto* pan = new QSlider(Qt::Horizontal, grp);
        pan->setRange(-100, 100);
        pan->setValue(0);
        pan->setToolTip(tr("Pan"));
        connect(pan, &QSlider::valueChanged, this, [ch](int val) {
            Mixcast4Manager::instance().setChannelStrip(ch, "pan", val / 100.0f);
        });
        v->addWidget(pan);

        m_mutes[ch] = new QPushButton(tr("Mute"), grp);
        m_mutes[ch]->setCheckable(true);
        connect(m_mutes[ch], &QPushButton::toggled, this, [ch](bool on) {
            Mixcast4Manager::instance().setChannelStrip(ch, "mute", on);
        });
        v->addWidget(m_mutes[ch]);
        bodyRow->addWidget(grp);
    }

    // Master & Monitor + Soundpads
    auto* rightCol = new QVBoxLayout();

    auto* monGrp = new QGroupBox(tr("Master & Monitor"), this);
    auto* monLay = new QVBoxLayout(monGrp);

    auto* mstRow = new QHBoxLayout();
    mstRow->addWidget(new QLabel(tr("Master"), monGrp));
    auto* mstGain = new QSlider(Qt::Horizontal, monGrp);
    mstGain->setRange(0, 150);
    mstGain->setValue(100);
    connect(mstGain, &QSlider::valueChanged, this, [](int v) {
        if (auto* hid = Mixcast4Manager::instance().hid()) hid->setMasterGain(v / 100.0f);
    });
    auto* mstMute = new QPushButton(tr("Mute"), monGrp);
    mstMute->setCheckable(true);
    connect(mstMute, &QPushButton::toggled, this, [](bool on) {
        if (auto* hid = Mixcast4Manager::instance().hid()) hid->setMasterMute(on);
    });
    mstRow->addWidget(mstGain, 1);
    mstRow->addWidget(mstMute);
    monLay->addLayout(mstRow);

    auto* monRow = new QHBoxLayout();
    monRow->addWidget(new QLabel(tr("Monitor"), monGrp));
    auto* monLvl = new QSlider(Qt::Horizontal, monGrp);
    monLvl->setRange(0, 100);
    monLvl->setValue(80);
    connect(monLvl, &QSlider::valueChanged, this, [](int v) {
        if (auto* hid = Mixcast4Manager::instance().hid()) hid->setMonitorLevel(v / 100.0f);
    });
    monRow->addWidget(monLvl, 1);
    monLay->addLayout(monRow);

    auto* monBtns = new QHBoxLayout();
    auto* monMute = new QPushButton(tr("Mute"), monGrp);
    monMute->setCheckable(true);
    connect(monMute, &QPushButton::toggled, this, [](bool on) {
        if (auto* hid = Mixcast4Manager::instance().hid()) hid->setMonitorMute(on);
    });
    auto* monMono = new QPushButton(tr("Mono"), monGrp);
    monMono->setCheckable(true);
    connect(monMono, &QPushButton::toggled, this, [](bool on) {
        if (auto* hid = Mixcast4Manager::instance().hid()) hid->setMonitorMono(on);
    });
    auto* monDim = new QPushButton(tr("Dim"), monGrp);
    monDim->setCheckable(true);
    connect(monDim, &QPushButton::toggled, this, [](bool on) {
        if (auto* hid = Mixcast4Manager::instance().hid()) hid->setMonitorDim(on);
    });
    monBtns->addWidget(monMute);
    monBtns->addWidget(monMono);
    monBtns->addWidget(monDim);
    monLay->addLayout(monBtns);
    rightCol->addWidget(monGrp);

    auto* padGrp = new QGroupBox(tr("Soundpads"), this);
    auto* padLay = new QHBoxLayout(padGrp);
    for (int p = 0; p < 4; ++p) {
        auto* padBtn = new QPushButton(tr("Pad %1").arg(p + 1), padGrp);
        padBtn->setCheckable(true);
        connect(padBtn, &QPushButton::toggled, this, [p](bool on) {
            if (auto* hid = Mixcast4Manager::instance().hid()) hid->setSoundpadPlaying(p, on);
        });
        padLay->addWidget(padBtn);
    }
    rightCol->addWidget(padGrp);
    rightCol->addStretch();

    bodyRow->addLayout(rightCol, 1);
    mainLayout->addLayout(bodyRow, 1);

    // Presets
    auto* presetRow = new QHBoxLayout();
    m_presetCombo = new QComboBox(this);
    m_presetCombo->addItems(Mixcast4Manager::instance().availablePresets());
    auto* loadBtn = new QPushButton(tr("Load Preset"), this);
    connect(loadBtn, &QPushButton::clicked, this, [this]() {
        if (!m_presetCombo->currentText().isEmpty()) {
            Mixcast4Manager::instance().loadPreset(m_presetCombo->currentText());
        }
    });
    auto* saveBtn = new QPushButton(tr("Save Preset..."), this);
    connect(saveBtn, &QPushButton::clicked, this, [this]() {
        bool ok = false;
        QString name = QInputDialog::getText(this, tr("Save Mixcast Preset"), tr("Preset name:"), QLineEdit::Normal, "", &ok);
        if (ok && !name.trimmed().isEmpty()) {
            Mixcast4Manager::instance().savePreset(name.trimmed());
            m_presetCombo->clear();
            m_presetCombo->addItems(Mixcast4Manager::instance().availablePresets());
            m_presetCombo->setCurrentText(name.trimmed());
        }
    });
    presetRow->addWidget(new QLabel(tr("Preset:"), this));
    presetRow->addWidget(m_presetCombo, 1);
    presetRow->addWidget(loadBtn);
    presetRow->addWidget(saveBtn);
    mainLayout->addLayout(presetRow);
}

void MixcastPanel::refreshStatus()
{
    auto& mgr = Mixcast4Manager::instance();
    bool conn = mgr.isConnected();
    m_statusLabel->setText(conn ? tr("Mixcast 4 Status: Connected via USB HID")
                                : tr("Mixcast 4 Status: Not connected (connect USB and click Scan Device)"));
    m_statusLabel->setStyleSheet(conn ? "color: #00cc44; font-weight: bold;" : "color: #ffaa44;");
    for (int ch = 0; ch < 4; ++ch) {
        if (m_gains[ch]) {
            m_gains[ch]->blockSignals(true);
            m_gains[ch]->setValue(static_cast<int>(mgr.getChannelStrip(ch, "gain").toFloat() * 100.0f));
            m_gains[ch]->blockSignals(false);
        }
        if (m_mutes[ch]) {
            m_mutes[ch]->blockSignals(true);
            m_mutes[ch]->setChecked(mgr.getChannelStrip(ch, "mute").toBool());
            m_mutes[ch]->blockSignals(false);
        }
    }
}
