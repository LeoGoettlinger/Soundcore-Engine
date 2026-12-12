#include "TrackHeaderWidget.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QComboBox>
#include <QScrollArea>
#include <QDebug>

TrackHeaderWidget::TrackHeaderWidget(QWidget* parent)
    : QWidget(parent)
{
    setFixedWidth(200);
    setStyleSheet("background: #1e1e1e; border-right: 1px solid #333;");

    auto* scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scrollArea->setStyleSheet("QScrollArea { border: none; background: transparent; }");

    auto* container = new QWidget();
    m_layout = new QVBoxLayout(container);
    m_layout->setContentsMargins(4, 4, 4, 4);
    m_layout->setSpacing(2);
    m_layout->addStretch();

    scrollArea->setWidget(container);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->addWidget(scrollArea);
}

TrackHeaderWidget::~TrackHeaderWidget() = default;

void TrackHeaderWidget::setTrackCount(int count)
{
    // Clear tracking lists (widgets are owned by layout/container)
    m_armButtons.clear();
    m_muteButtons.clear();
    m_soloButtons.clear();
    m_monitorCombos.clear();
    m_nameLabels.clear();

    // Remove all items and widgets cleanly
    QLayoutItem* item;
    while ((item = m_layout->takeAt(0)) != nullptr) {
        if (item->widget()) {
            delete item->widget();
        }
        delete item;
    }

    // Create headers for each track
    for (int i = 0; i < count; ++i) {
        createTrackHeader(i);
    }

    m_layout->addStretch();
}

void TrackHeaderWidget::createTrackHeader(int track)
{
    auto* header = new QWidget();
    header->setFixedHeight(32);
    auto* layout = new QHBoxLayout(header);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(4);

    // Track number
    QLabel* numLabel = new QLabel(QString("%1").arg(track + 1, 2, 10, QChar('0')));
    numLabel->setFixedWidth(24);
    numLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    numLabel->setStyleSheet("color: #888; font-size: 10px; font-family: monospace;");
    layout->addWidget(numLabel);

    // Arm button
    QPushButton* armBtn = new QPushButton("●");
    armBtn->setCheckable(true);
    armBtn->setFixedSize(20, 20);
    armBtn->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 2px; font-size: 10px; }"
                          "QPushButton:checked { background: #cc0000; }");
    connect(armBtn, &QPushButton::toggled, this, [this, track](bool on) {
        emit armChanged(track, on);
    });
    m_armButtons.append(armBtn);
    layout->addWidget(armBtn);

    // Mute button
    QPushButton* muteBtn = new QPushButton("M");
    muteBtn->setCheckable(true);
    muteBtn->setFixedSize(20, 20);
    muteBtn->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 2px; font-size: 9px; }"
                           "QPushButton:checked { background: #ff6600; }");
    connect(muteBtn, &QPushButton::toggled, this, [this, track](bool on) {
        emit muteChanged(track, on);
    });
    m_muteButtons.append(muteBtn);
    layout->addWidget(muteBtn);

    // Solo button
    QPushButton* soloBtn = new QPushButton("S");
    soloBtn->setCheckable(true);
    soloBtn->setFixedSize(20, 20);
    soloBtn->setStyleSheet("QPushButton { background: #2a2a2a; border: 1px solid #444; color: #fff; border-radius: 2px; font-size: 9px; }"
                           "QPushButton:checked { background: #00aa00; }");
    connect(soloBtn, &QPushButton::toggled, this, [this, track](bool on) {
        emit soloChanged(track, on);
    });
    m_soloButtons.append(soloBtn);
    layout->addWidget(soloBtn);

    // Monitor mode
    QComboBox* monitorCombo = new QComboBox();
    monitorCombo->addItems({"Off", "Auto", "On"});
    monitorCombo->setToolTip(tr("On routes live input to the master even when stopped. Use headphones to avoid feedback."));
    monitorCombo->setCurrentIndex(1);
    monitorCombo->setFixedWidth(50);
    monitorCombo->setStyleSheet("QComboBox { background: #2a2a2a; border: 1px solid #444; color: #fff; padding: 2px; font-size: 9px; }");
    connect(monitorCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, track](int mode) {
        emit monitorChanged(track, mode);
    });
    m_monitorCombos.append(monitorCombo);
    layout->addWidget(monitorCombo);

    // Track name
    QLabel* nameLabel = new QLabel(QString("Track %1").arg(track + 1));
    nameLabel->setStyleSheet("color: #fff; font-size: 10px;");
    nameLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    layout->addWidget(nameLabel);

    m_nameLabels.append(nameLabel);
    m_layout->insertWidget(m_layout->count() - 1, header); // Insert before stretch
}

void TrackHeaderWidget::setTrackArmed(int track, bool armed)
{
    if (track < 0 || track >= m_armButtons.size()) return;
    m_armButtons[track]->blockSignals(true);
    m_armButtons[track]->setChecked(armed);
    m_armButtons[track]->blockSignals(false);
}

void TrackHeaderWidget::setTrackMuted(int track, bool muted)
{
    if (track < 0 || track >= m_muteButtons.size()) return;
    m_muteButtons[track]->blockSignals(true);
    m_muteButtons[track]->setChecked(muted);
    m_muteButtons[track]->blockSignals(false);
}

void TrackHeaderWidget::setTrackSolo(int track, bool solo)
{
    if (track < 0 || track >= m_soloButtons.size()) return;
    m_soloButtons[track]->blockSignals(true);
    m_soloButtons[track]->setChecked(solo);
    m_soloButtons[track]->blockSignals(false);
}

void TrackHeaderWidget::setTrackMonitor(int track, int mode)
{
    if (track < 0 || track >= m_monitorCombos.size()) return;
    m_monitorCombos[track]->blockSignals(true);
    m_monitorCombos[track]->setCurrentIndex(mode);
    m_monitorCombos[track]->blockSignals(false);
}

void TrackHeaderWidget::setTrackName(int track, const QString& name)
{
    if (track < 0 || track >= m_nameLabels.size()) return;
    m_nameLabels[track]->setText(name);
}