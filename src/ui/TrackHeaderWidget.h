#pragma once

#include <QWidget>
#include <QVBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QComboBox>
#include <QVector>

class TrackHeaderWidget : public QWidget
{
    Q_OBJECT
public:
    explicit TrackHeaderWidget(QWidget* parent = nullptr);
    ~TrackHeaderWidget() override;

    void setTrackCount(int count);
    void setTrackArmed(int track, bool armed);
    void setTrackMuted(int track, bool muted);
    void setTrackSolo(int track, bool solo);
    void setTrackMonitor(int track, int mode);
    void setTrackName(int track, const QString& name);

signals:
    void armChanged(int track, bool armed);
    void muteChanged(int track, bool muted);
    void soloChanged(int track, bool solo);
    void monitorChanged(int track, int mode); // 0=Off, 1=Auto, 2=On

private:
    void createTrackHeader(int track);

    QVector<QPushButton*> m_armButtons;
    QVector<QPushButton*> m_muteButtons;
    QVector<QPushButton*> m_soloButtons;
    QVector<QComboBox*> m_monitorCombos;
    QVector<QLabel*> m_nameLabels;
    QVBoxLayout* m_layout = nullptr;
};