#include "MixcastPanel.h"
#include "hardware/mixcast4/Mixcast4Manager.h"
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QVBoxLayout>

MixcastPanel::MixcastPanel(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("TASCAM Mixcast 4 Control Surface"));
    setMinimumSize(640, 360);
    setupUi();
    refreshStatus();

    auto& mgr = Mixcast4Manager::instance();
    connect(&mgr, &Mixcast4Manager::deviceConnected, this, &MixcastPanel::refreshStatus);
    connect(&mgr, &Mixcast4Manager::deviceDisconnected, this, &MixcastPanel::refreshStatus);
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

    // 4 Mic Strips
    auto* stripsRow = new QHBoxLayout();
    for (int ch = 0; ch < 4; ++ch) {
        auto* grp = new QGroupBox(tr("Mic %1").arg(ch + 1), this);
        auto* v = new QVBoxLayout(grp);

        m_gains[ch] = new QSlider(Qt::Vertical, grp);
        m_gains[ch]->setRange(0, 100);
        m_gains[ch]->setValue(75);
        connect(m_gains[ch], &QSlider::valueChanged, this, [ch](int val) {
            Mixcast4Manager::instance().setChannelStrip(ch, "gain", val / 100.0f);
        });
        v->addWidget(m_gains[ch], 1, Qt::AlignHCenter);

        m_mutes[ch] = new QPushButton(tr("Mute"), grp);
        m_mutes[ch]->setCheckable(true);
        connect(m_mutes[ch], &QPushButton::toggled, this, [ch](bool on) {
            Mixcast4Manager::instance().setChannelStrip(ch, "mute", on);
        });
        v->addWidget(m_mutes[ch]);
        stripsRow->addWidget(grp);
    }
    mainLayout->addLayout(stripsRow, 1);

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
    bool conn = Mixcast4Manager::instance().isConnected();
    m_statusLabel->setText(conn ? tr("Mixcast 4 Status: Connected via USB HID")
                                : tr("Mixcast 4 Status: Not connected (connect USB and click Scan Device)"));
    m_statusLabel->setStyleSheet(conn ? "color: #00cc44; font-weight: bold;" : "color: #ffaa44;");
}
