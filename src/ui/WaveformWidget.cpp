#include "WaveformWidget.h"
#include "core/audio/AudioEngine.h"
#include "core/audio/RingBuffer.h"
#include <QPainter>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QDebug>
#include <algorithm>

WaveformWidget::WaveformWidget(QWidget* parent)
    : QFrame(parent)
{
    setMinimumHeight(80);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
}

WaveformWidget::~WaveformWidget() = default;

void WaveformWidget::setAudioEngine(AudioEngine* engine)
{
    m_audioEngine = engine;
    // Could connect to level meter signals here
}

void WaveformWidget::setWaveformData(const QVector<float>& peaks)
{
    m_peaks = peaks;
    update();
}

void WaveformWidget::setPlayheadPosition(double position)
{
    m_playheadPos = qBound(0.0, position, 1.0);
    update();
}

void WaveformWidget::setSelection(double start, double end)
{
    m_selectionStart = qBound(0.0, start, 1.0);
    m_selectionEnd = qBound(0.0, end, 1.0);
    if (m_selectionStart > m_selectionEnd)
        std::swap(m_selectionStart, m_selectionEnd);
    update();
}

void WaveformWidget::clear()
{
    m_peaks.clear();
    m_playheadPos = 0.0;
    m_selectionStart = -1.0;
    m_selectionEnd = -1.0;
    update();
}

void WaveformWidget::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    // Background
    painter.fillRect(rect(), m_bgColor);

    // Grid
    drawGrid(painter);

    // Waveform
    drawWaveform(painter);

    // Selection
    drawSelection(painter);

    // Playhead
    drawPlayhead(painter);
}

void WaveformWidget::drawWaveform(QPainter& painter)
{
    if (m_peaks.isEmpty())
        return;

    int w = width();
    int h = height();
    int midY = h / 2;

    // Draw as filled area with gradient
    QPainterPath pathTop, pathBottom;
    pathTop.moveTo(0, midY);
    pathBottom.moveTo(0, midY);

    int peakCount = m_peaks.size() / 2; // min/max pairs
    if (peakCount <= 1)
        return;

    double step = (w - 1) / double(peakCount - 1);

    for (int i = 0; i < peakCount; ++i) {
        float minVal = m_peaks[i * 2];
        float maxVal = m_peaks[i * 2 + 1];
        double x = i * step;

        int yMin = midY - int(maxVal * midY);
        int yMax = midY - int(minVal * midY);

        pathTop.lineTo(x, yMin);
        pathBottom.lineTo(x, yMax);
    }

    pathTop.lineTo(w - 1, midY);
    pathBottom.lineTo(w - 1, midY);
    pathTop.closeSubpath();
    pathBottom.closeSubpath();

    // Fill
    QLinearGradient grad(0, 0, 0, h);
    grad.setColorAt(0, m_waveformColor.lighter(150));
    grad.setColorAt(0.5, m_waveformColor);
    grad.setColorAt(1, m_waveformColor.darker(150));
    painter.fillPath(pathTop, grad);

    grad.setColorAt(0, m_waveformColorAlt.lighter(150));
    grad.setColorAt(0.5, m_waveformColorAlt);
    grad.setColorAt(1, m_waveformColorAlt.darker(150));
    painter.fillPath(pathBottom, grad);

    // Outline
    QPen pen(m_waveformColor.darker(100));
    pen.setWidth(1);
    painter.setPen(pen);
    painter.drawPath(pathTop);
    painter.drawPath(pathBottom);
}

void WaveformWidget::drawPlayhead(QPainter& painter)
{
    int x = int(m_playheadPos * (width() - 1));
    QPen pen(m_playheadColor);
    pen.setWidth(2);
    painter.setPen(pen);
    painter.drawLine(x, 0, x, height());
}

void WaveformWidget::drawSelection(QPainter& painter)
{
    if (m_selectionStart < 0 || m_selectionEnd < 0)
        return;

    int x1 = int(m_selectionStart * (width() - 1));
    int x2 = int(m_selectionEnd * (width() - 1));

    painter.fillRect(x1, 0, x2 - x1, height(), m_selectionColor);

    // Selection handles
    QPen pen(m_playheadColor);
    pen.setWidth(2);
    painter.setPen(pen);
    painter.drawLine(x1, 0, x1, height());
    painter.drawLine(x2, 0, x2, height());
}

void WaveformWidget::drawGrid(QPainter& painter)
{
    QPen pen(m_gridColor);
    pen.setWidth(1);
    pen.setStyle(Qt::DotLine);
    painter.setPen(pen);

    int w = width();
    int h = height();

    // Time markers (every 10% by default)
    for (int i = 0; i <= 10; ++i) {
        double pos = i * 0.1;
        int x = int(pos * (w - 1));
        painter.drawLine(x, 0, x, h);
    }

    // Center line
    pen.setColor(m_gridColor.lighter(120));
    pen.setStyle(Qt::SolidLine);
    painter.setPen(pen);
    painter.drawLine(0, h / 2, w, h / 2);
}

void WaveformWidget::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton)
        return;

    double pos = event->position().x() / double(width() - 1);
    pos = qBound(0.0, pos, 1.0);

    // Check if clicking on playhead
    int playheadX = int(m_playheadPos * (width() - 1));
    if (qAbs(event->position().x() - playheadX) <= 5) {
        m_draggingPlayhead = true;
        return;
    }

    // Check selection handles
    if (m_selectionStart >= 0 && m_selectionEnd >= 0) {
        int selStartX = int(m_selectionStart * (width() - 1));
        int selEndX = int(m_selectionEnd * (width() - 1));

        if (qAbs(event->position().x() - selStartX) <= 5) {
            m_draggingSelection = true;
            m_dragHandle = 1;
            return;
        }
        if (qAbs(event->position().x() - selEndX) <= 5) {
            m_draggingSelection = true;
            m_dragHandle = 2;
            return;
        }

        // Click inside selection
        if (pos >= m_selectionStart && pos <= m_selectionEnd) {
            m_draggingSelection = true;
            m_dragHandle = 3; // Move whole selection
            return;
        }
    }

    // Click on empty area - set playhead
    emit positionClicked(pos);
}

void WaveformWidget::mouseMoveEvent(QMouseEvent* event)
{
    double pos = event->position().x() / double(width() - 1);
    pos = qBound(0.0, pos, 1.0);

    if (m_draggingPlayhead) {
        emit positionClicked(pos);
    } else if (m_draggingSelection) {
        double selWidth = m_selectionEnd - m_selectionStart;
        if (m_dragHandle == 1) {
            m_selectionStart = qMin(pos, m_selectionEnd - 0.001);
        } else if (m_dragHandle == 2) {
            m_selectionEnd = qMax(pos, m_selectionStart + 0.001);
        } else if (m_dragHandle == 3) {
            double newStart = pos - selWidth / 2.0;
            double newEnd = pos + selWidth / 2.0;
            if (newStart < 0) {
                newStart = 0;
                newEnd = selWidth;
            } else if (newEnd > 1) {
                newEnd = 1;
                newStart = 1 - selWidth;
            }
            m_selectionStart = newStart;
            m_selectionEnd = newEnd;
        }
        emit selectionChanged(m_selectionStart, m_selectionEnd);
    }

    update();
}

void WaveformWidget::mouseReleaseEvent(QMouseEvent* event)
{
    Q_UNUSED(event);
    m_draggingPlayhead = false;
    m_draggingSelection = false;
    m_dragHandle = 0;
}

void WaveformWidget::wheelEvent(QWheelEvent* event)
{
    // Zoom with Ctrl, scroll horizontally otherwise
    if (event->modifiers() & Qt::ControlModifier) {
        double zoomFactor = event->angleDelta().y() > 0 ? 1.1 : 0.9;
        m_zoom = qBound(0.1, m_zoom * zoomFactor, 100.0);
    } else {
        m_offset += event->angleDelta().x() * 0.001;
        m_offset = qBound(0.0, m_offset, 1.0 - 1.0 / m_zoom);
    }
    update();
}