#include "EditorApp/CurveEditorWidget.h"

#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

#include <algorithm>
#include <cmath>

namespace editor::app {

namespace {
constexpr double kMargin = 8.0;
constexpr double kReach = 9.0;  // pixel entro cui si prende un punto
}  // namespace

CurveEditorWidget::CurveEditorWidget(QWidget* parent) : QWidget(parent)
{
    setMinimumSize(120, 120);
    setToolTip(QStringLiteral("Clic: aggiunge un punto. Trascina un punto per spostarlo. Doppio clic o clic destro su un punto: lo toglie "
                              "(gli estremi si muovono solo in verticale)"));
}

QRectF CurveEditorWidget::plot() const
{
    const double side = std::max(20.0, std::min(width(), height()) - 2.0 * kMargin);
    return QRectF((width() - side) / 2.0, (height() - side) / 2.0, side, side);
}

QPointF CurveEditorWidget::pointToPosition(double x, double y) const
{
    const QRectF r = plot();
    return QPointF(r.left() + x * r.width(), r.bottom() - y * r.height());
}

void CurveEditorWidget::positionToPoint(const QPointF& position, double& x, double& y) const
{
    const QRectF r = plot();
    x = std::clamp((position.x() - r.left()) / r.width(), 0.0, 1.0);
    y = std::clamp((r.bottom() - position.y()) / r.height(), 0.0, 1.0);
}

core::Curve CurveEditorWidget::shownPoints() const
{
    if (current().empty())
        return {{0.0, 0.0}, {1.0, 1.0}};
    return current();
}

int CurveEditorWidget::pointAt(const QPointF& position) const
{
    const core::Curve points = shownPoints();
    int best = -1;
    double bestDistance = kReach;
    for (int i = 0; i < static_cast<int>(points.size()); ++i) {
        const QPointF p = pointToPosition(points[static_cast<std::size_t>(i)].x, points[static_cast<std::size_t>(i)].y);
        const double d = std::hypot(p.x() - position.x(), p.y() - position.y());
        if (d <= bestDistance) {
            bestDistance = d;
            best = i;
        }
    }
    return best;
}

bool CurveEditorWidget::isEndpoint(const core::Curve& curve, int index) const
{
    const int last = static_cast<int>(curve.size()) - 1;
    return (index == 0 && curve[0].x == 0.0) || (index == last && curve[static_cast<std::size_t>(last)].x == 1.0);
}

void CurveEditorWidget::setCurves(const core::ColorCurves& curves)
{
    if (dragIndex_ >= 0 || curves == curves_)
        return;
    curves_ = curves;
    update();
}

void CurveEditorWidget::setChannel(core::CurveChannel channel)
{
    if (channel == channel_)
        return;
    channel_ = channel;
    dragIndex_ = -1;
    update();
}

void CurveEditorWidget::emitChanged()
{
    update();
    if (onChanged)
        onChanged(curves_);
}

void CurveEditorWidget::resetCurrent()
{
    if (current().empty())
        return;
    current().clear();
    dragIndex_ = -1;
    emitChanged();
}

void CurveEditorWidget::removePoint(int index)
{
    core::Curve& curve = current();
    if (curve.empty() || index < 0 || index >= static_cast<int>(curve.size()) || isEndpoint(curve, index))
        return;
    curve.erase(curve.begin() + index);
    emitChanged();
}

void CurveEditorWidget::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = plot();
    p.fillRect(r, QColor(24, 24, 24));
    p.setPen(QPen(QColor(70, 70, 70), 1.0));
    for (int i = 1; i < 4; ++i) {
        const double f = i / 4.0;
        p.drawLine(QPointF(r.left() + f * r.width(), r.top()), QPointF(r.left() + f * r.width(), r.bottom()));
        p.drawLine(QPointF(r.left(), r.top() + f * r.height()), QPointF(r.right(), r.top() + f * r.height()));
    }
    p.setPen(QPen(QColor(110, 110, 110), 1.0, Qt::DashLine));
    p.drawLine(pointToPosition(0.0, 0.0), pointToPosition(1.0, 1.0));
    p.setPen(QPen(palette().color(QPalette::Mid), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRect(r);
    static const QColor colors[core::kCurveCount] = {QColor(235, 235, 235), QColor(255, 90, 90), QColor(80, 220, 90), QColor(90, 140, 255)};
    const QColor color = colors[static_cast<int>(channel_)];
    // Le altre curve cambiate, appena visibili, per vedere come lavorano insieme.
    for (int i = 0; i < core::kCurveCount; ++i) {
        const core::Curve& other = curves_.curve[static_cast<std::size_t>(i)];
        if (i == static_cast<int>(channel_) || other.empty())
            continue;
        QPainterPath path;
        for (int s = 0; s <= 96; ++s) {
            const double x = s / 96.0;
            const QPointF pos = pointToPosition(x, core::evaluateCurve(other, x));
            s == 0 ? path.moveTo(pos) : path.lineTo(pos);
        }
        QColor faint = colors[i];
        faint.setAlpha(70);
        p.setPen(QPen(faint, 1.0));
        p.drawPath(path);
    }
    QPainterPath path;
    for (int s = 0; s <= 128; ++s) {
        const double x = s / 128.0;
        const QPointF pos = pointToPosition(x, core::evaluateCurve(current(), x));
        s == 0 ? path.moveTo(pos) : path.lineTo(pos);
    }
    p.setPen(QPen(color, 1.8));
    p.drawPath(path);
    const core::Curve points = shownPoints();
    for (int i = 0; i < static_cast<int>(points.size()); ++i) {
        const QPointF pos = pointToPosition(points[static_cast<std::size_t>(i)].x, points[static_cast<std::size_t>(i)].y);
        p.setPen(QPen(QColor(15, 15, 15), 1.5));
        p.setBrush(i == dragIndex_ ? QColor(255, 255, 255) : color);
        p.drawEllipse(pos, 4.0, 4.0);
    }
}

void CurveEditorWidget::mousePressEvent(QMouseEvent* event)
{
    const QPointF pos = event->position();
    int index = pointAt(pos);
    if (event->button() == Qt::RightButton) {
        if (index >= 0 && !current().empty())
            removePoint(index);
        return;
    }
    if (event->button() != Qt::LeftButton)
        return;
    if (index < 0) {
        // Un punto nuovo dove si è cliccato (sulla curva vuota compaiono prima i due estremi).
        if (current().size() >= core::kMaxCurvePoints)
            return;
        if (current().empty())
            current() = {{0.0, 0.0}, {1.0, 1.0}};
        core::CurvePoint point;
        positionToPoint(pos, point.x, point.y);
        core::Curve& curve = current();
        const auto at = std::upper_bound(curve.begin(), curve.end(), point, [](const core::CurvePoint& a, const core::CurvePoint& b) { return a.x < b.x; });
        index = static_cast<int>(curve.insert(at, point) - curve.begin());
        dragFixedX_ = false;
        dragIndex_ = index;
        emitChanged();
        return;
    }
    if (current().empty())
        current() = {{0.0, 0.0}, {1.0, 1.0}};  // si comincia a modificare la diagonale
    dragFixedX_ = isEndpoint(current(), index);
    dragIndex_ = index;
    update();
}

void CurveEditorWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (dragIndex_ < 0 || !(event->buttons() & Qt::LeftButton))
        return;
    core::Curve& curve = current();
    if (dragIndex_ >= static_cast<int>(curve.size()))
        return;
    double x = 0.0;
    double y = 0.0;
    positionToPoint(event->position(), x, y);
    core::CurvePoint& point = curve[static_cast<std::size_t>(dragIndex_)];
    if (!dragFixedX_) {
        const double lo = dragIndex_ > 0 ? curve[static_cast<std::size_t>(dragIndex_ - 1)].x + core::kMinCurveGap : 0.0;
        const double hi = dragIndex_ + 1 < static_cast<int>(curve.size()) ? curve[static_cast<std::size_t>(dragIndex_ + 1)].x - core::kMinCurveGap : 1.0;
        x = std::clamp(x, lo, std::max(lo, hi));
        point.x = x;
    }
    point.y = y;
    emitChanged();
}

void CurveEditorWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && dragIndex_ >= 0) {
        dragIndex_ = -1;
        update();
    }
}

void CurveEditorWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton)
        return;
    // Il primo clic del doppio clic ha preso (o creato) un punto: il doppio clic lo toglie, se non è un estremo.
    dragIndex_ = -1;
    const int index = pointAt(event->position());
    if (index >= 0 && !current().empty())
        removePoint(index);
}

}  // namespace editor::app
