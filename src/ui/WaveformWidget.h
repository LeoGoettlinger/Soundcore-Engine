#pragma once

#include <QFrame>
#include <QPainter>
#include <QPainterPath>
#include <QVector>
#include <QMutex>
#include <QPen>
#include <QColor>
#include <QLinearGradient>

class AudioEngine;

class WaveformWidget : public QFrame
{
    Q_OBJECT
public:
    explicit WaveformWidget(QWidget* parent = nullptr);
    ~WaveformWidget() override;

    void setAudioEngine(AudioEngine* engine);
    // Invalid values become silence; out-of-range peaks are clipped for display.
    void setWaveformData(const QVector<float>& peaks); // Min/max pairs
    void setPlayheadPosition(double position); // 0.0 - 1.0
    const QVector<float>& waveformData() const { return m_peaks; }
    double playheadPosition() const { return m_playheadPos; }
    void setSelectionEnabled(bool enabled);
    void setSelection(double start, double end);
    void clear();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

signals:
    void positionClicked(double position);
    void selectionChanged(double start, double end);

private:
    void drawWaveform(QPainter& painter);
    void drawPlayhead(QPainter& painter);
    void drawSelection(QPainter& painter);
    void drawGrid(QPainter& painter);

    AudioEngine* m_audioEngine = nullptr;
    QVector<float> m_peaks; // Min/max pairs for each pixel column
    double m_playheadPos = 0.0;
    double m_selectionStart = -1.0;
    double m_selectionEnd = -1.0;
    double m_zoom = 1.0;
    double m_offset = 0.0;
    bool m_selectionEnabled = true;
    bool m_draggingPlayhead = false;
    bool m_draggingSelection = false;
    int m_dragHandle = 0; // 0=none, 1=start, 2=end, 3=move, 4=new selection
    double m_selectionAnchor = 0.0;

    QColor m_waveformColor = QColor(0x00, 0xaa, 0xff);
    QColor m_waveformColorAlt = QColor(0xff, 0x66, 0x00);
    QColor m_playheadColor = QColor(0xff, 0xff, 0xff);
    QColor m_selectionColor = QColor(0x00, 0xaa, 0xff, 80);
    QColor m_gridColor = QColor(0x44, 0x44, 0x44);
    QColor m_bgColor = QColor(0x1a, 0x1a, 0x1a);
};