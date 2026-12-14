#include "WaveformWidget.h"
#include "core/audio/AudioEngine.h"
#include "core/audio/RingBuffer.h"
#include <QPainter>
#include <QPainterPath>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QDebug>
#include <algorithm>
#include <cmath>

WaveformWidget::WaveformWidget(QWidget* parent)
    : QFrame(parent)
{
    setMinimumHeight(80);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setToolTip(tr("Click to seek; Shift-drag to select a range."));
}

WaveformWidget::~WaveformWidget() = default;

void WaveformWidget::setAudioEngine(AudioEngine* engine)
{
    m_audioEngine = engine;
}

void WaveformWidget::setWaveformData(const QVector<float>& peaks)
{
    m_peaks = peaks;
    if (m_peaks.size() % 2 != 0) m_peaks.removeLast();
    for (float& peak : m_peaks)
        peak = std::isfinite(peak) ? std::clamp(peak, -1.0f, 1.0f) : 0.0f;
    update();
}

void WaveformWidget::setPlayheadPosition(double position)
{
    if (!std::isfinite(position)) return;
    m_playheadPos = qBound(0.0, position, 1.0);
    update();
}

void WaveformWidget::setSelectionEnabled(bool enabled)
{
    m_selectionEnabled = enabled;
    if (!enabled) {
        m_selectionStart = m_selectionEnd = -1.0;
        m_draggingSelection = false;
        m_dragHandle = 0;
    }
    setToolTip(enabled ? tr("Click to seek; Shift-drag to select a range.")
                       : tr("Click to seek."));
    update();
}

void WaveformWidget::setSelection(double start, double end)
{
    if (!std::isfinite(start) || !std::isfinite(end)) return;
    m_selectionStart = qBound(0.0, start, 1.0);
    m_selectionEnd = qBound(0.0, end, 1.0);
    if (m_selectionStart > m_selectionEnd)
        std::swap(m_selectionStart, m_selectionEnd);
    update();
}

void WaveformWidget::clear()
{
    m_peaks.clear();
    m_draggingPlayhead = false;
    m_draggingSelection = false;
    m_dragHandle = 0;
    m_playheadPos = 0.0;
    m_selectionStart = -1.0;
    m_selectionEnd = -1.0;
    m_zoom = 1.0;
    m_offset = 0.0;
    update();
}

void WaveformWidget::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    painter.fillRect(rect(), m_bgColor);
    drawGrid(painter);
    drawWaveform(painter);
    drawSelection(painter);
    drawPlayhead(painter);
}

void WaveformWidget::drawWaveform(QPainter& painter)
{
    if (m_peaks.isEmpty() || width() <= 1)
        return;

    int w = width();
    int h = height();
    int midY = h / 2;

    int peakCount = m_peaks.size() / 2;
    if (peakCount <= 1)
        return;

    double span = 1.0 / qMax(1.0, m_zoom);
    double startNorm = qBound(0.0, m_offset, 1.0 - span);
    double endNorm = startNorm + span;

    int firstIdx = qBound(0, static_cast<int>(startNorm * (peakCount - 1)), peakCount - 1);
    int lastIdx = qBound(firstIdx + 1, static_cast<int>(std::ceil(endNorm * (peakCount - 1))), peakCount - 1);

    QPainterPath pathTop, pathBottom;
    bool started = false;

    for (int i = firstIdx; i <= lastIdx; ++i) {
        double norm = static_cast<double>(i) / (peakCount - 1);
        double x = ((norm - startNorm) / span) * (w - 1);

        float minVal = m_peaks[i * 2];
        float maxVal = m_peaks[i * 2 + 1];

        int yTop = midY - static_cast<int>(maxVal * midY);
        int yBot = midY - static_cast<int>(minVal * midY);

        if (!started) {
            pathTop.moveTo(x, midY);
            pathBottom.moveTo(x, midY);
            started = true;
        }
        pathTop.lineTo(x, yTop);
        pathBottom.lineTo(x, yBot);
    }

    if (!started)
        return;

    double lastNorm = static_cast<double>(lastIdx) / (peakCount - 1);
    double endX = ((lastNorm - startNorm) / span) * (w - 1);
    pathTop.lineTo(endX, midY);
    pathBottom.lineTo(endX, midY);
    pathTop.closeSubpath();
    pathBottom.closeSubpath();

    QLinearGradient grad(0, 0, 0, h);
    grad.setColorAt(0, m_waveformColor.lighter(150));
    grad.setColorAt(0.5, m_waveformColor);
    grad.setColorAt(1, m_waveformColor.darker(150));
    painter.fillPath(pathTop, grad);

    grad.setColorAt(0, m_waveformColorAlt.lighter(150));
    grad.setColorAt(0.5, m_waveformColorAlt);
    grad.setColorAt(1, m_waveformColorAlt.darker(150));
    painter.fillPath(pathBottom, grad);

    QPen pen(m_waveformColor.darker(100));
    pen.setWidth(1);
    painter.setPen(pen);
    painter.drawPath(pathTop);
    painter.drawPath(pathBottom);
}

void WaveformWidget::drawPlayhead(QPainter& painter)
{
    double span = 1.0 / qMax(1.0, m_zoom);
    double startNorm = qBound(0.0, m_offset, 1.0 - span);
    if (m_playheadPos < startNorm || m_playheadPos > startNorm + span)
        return;

    int x = static_cast<int>(((m_playheadPos - startNorm) / span) * (width() - 1));
    QPen pen(m_playheadColor);
    pen.setWidth(2);
    painter.setPen(pen);
    painter.drawLine(x, 0, x, height());
}

void WaveformWidget::drawSelection(QPainter& painter)
{
    if (m_selectionStart < 0 || m_selectionEnd < 0)
        return;

    double span = 1.0 / qMax(1.0, m_zoom);
    double startNorm = qBound(0.0, m_offset, 1.0 - span);

    int x1 = static_cast<int>(((m_selectionStart - startNorm) / span) * (width() - 1));
    int x2 = static_cast<int>(((m_selectionEnd - startNorm) / span) * (width() - 1));
    if (x2 < 0 || x1 > width())
        return;

    painter.fillRect(x1, 0, qMax(1, x2 - x1), height(), m_selectionColor);

    QPen pen(m_playheadColor);
    pen.setWidth(2);
    painter.setPen(pen);
    if (x1 >= 0 && x1 <= width()) painter.drawLine(x1, 0, x1, height());
    if (x2 >= 0 && x2 <= width()) painter.drawLine(x2, 0, x2, height());
}

void WaveformWidget::drawGrid(QPainter& painter)
{
    QPen pen(m_gridColor);
    pen.setWidth(1);
    pen.setStyle(Qt::DotLine);
    painter.setPen(pen);

    int w = width();
    int h = height();

    for (int i = 0; i <= 10; ++i) {
        double pos = i * 0.1;
        int x = static_cast<int>(pos * (w - 1));
        painter.drawLine(x, 0, x, h);
    }

    pen.setColor(m_gridColor.lighter(120));
    pen.setStyle(Qt::SolidLine);
    painter.setPen(pen);
    painter.drawLine(0, h / 2, w, h / 2);
}

void WaveformWidget::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || width() <= 1)
        return;

    double span = 1.0 / qMax(1.0, m_zoom);
    double startNorm = qBound(0.0, m_offset, 1.0 - span);
    double localX = event->position().x() / double(width() - 1);
    double pos = qBound(0.0, startNorm + localX * span, 1.0);

    if (m_selectionEnabled && (event->modifiers() & Qt::ShiftModifier)) {
        m_selectionAnchor = pos;
        m_selectionStart = m_selectionEnd = pos;
        m_draggingSelection = true;
        m_dragHandle = 4;
        emit selectionChanged(pos, pos);
        update();
        return;
    }

    int playheadX = static_cast<int>(((m_playheadPos - startNorm) / span) * (width() - 1));
    if (qAbs(event->position().x() - playheadX) <= 5) {
        m_draggingPlayhead = true;
        return;
    }

    if (m_selectionEnabled && m_selectionStart >= 0 && m_selectionEnd >= 0) {
        int selStartX = static_cast<int>(((m_selectionStart - startNorm) / span) * (width() - 1));
        int selEndX = static_cast<int>(((m_selectionEnd - startNorm) / span) * (width() - 1));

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

        if (pos >= m_selectionStart && pos <= m_selectionEnd) {
            m_draggingSelection = true;
            m_dragHandle = 3;
            return;
        }
    }

    emit positionClicked(pos);
}

void WaveformWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (width() <= 1)
        return;

    double span = 1.0 / qMax(1.0, m_zoom);
    double startNorm = qBound(0.0, m_offset, 1.0 - span);
    double localX = event->position().x() / double(width() - 1);
    double pos = qBound(0.0, startNorm + localX * span, 1.0);

    if (m_draggingPlayhead) {
        emit positionClicked(pos);
    } else if (m_draggingSelection) {
        double selWidth = m_selectionEnd - m_selectionStart;
        if (m_dragHandle == 1) {
            m_selectionStart = qMin(pos, m_selectionEnd - 0.001);
        } else if (m_dragHandle == 2) {
            m_selectionEnd = qMax(pos, m_selectionStart + 0.001);
        } else if (m_dragHandle == 4) {
            m_selectionStart = std::min(m_selectionAnchor, pos);
            m_selectionEnd = std::max(m_selectionAnchor, pos);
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
    if (event->modifiers() & Qt::ControlModifier) {
        double oldSpan = 1.0 / qMax(1.0, m_zoom);
        double cursorFrac = (width() > 1) ? qBound(0.0, event->position().x() / double(width() - 1), 1.0) : 0.5;
        double anchorNorm = m_offset + cursorFrac * oldSpan;

        double zoomFactor = event->angleDelta().y() > 0 ? 1.2 : 1.0 / 1.2;
        m_zoom = qBound(1.0, m_zoom * zoomFactor, 64.0);

        double newSpan = 1.0 / m_zoom;
        m_offset = qBound(0.0, anchorNorm - cursorFrac * newSpan, qMax(0.0, 1.0 - newSpan));
    } else {
        double span = 1.0 / qMax(1.0, m_zoom);
        double delta = (event->angleDelta().x() != 0 ? event->angleDelta().x() : event->angleDelta().y()) * -0.0005 * span;
        m_offset = qBound(0.0, m_offset + delta, qMax(0.0, 1.0 - span));
    }
    update();
}
