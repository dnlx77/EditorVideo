#include "EditorApp/ColorWheelWidget.h"

#include <QtGui/QConicalGradient>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QRadialGradient>

#include <algorithm>
#include <cmath>

namespace editor::app {

ColorWheelWidget::ColorWheelWidget(QWidget* parent) : QWidget(parent)
{
    setFixedSize(kSize, kSize);
    setToolTip(QStringLiteral("Trascina il puntino verso la tinta che vuoi dare (più è lontano dal centro più è forte). "
                              "Doppio clic: torna al centro"));
}

QPointF ColorWheelWidget::center() const
{
    return QPointF(width() / 2.0, height() / 2.0);
}

double ColorWheelWidget::radius() const
{
    return std::min(width(), height()) / 2.0 - 3.0;
}

QPointF ColorWheelWidget::pointToPosition(double x, double y) const
{
    return QPointF(center().x() + x * radius(), center().y() - y * radius());
}

void ColorWheelWidget::positionToPoint(const QPointF& position, double& x, double& y) const
{
    x = (position.x() - center().x()) / radius();
    y = (center().y() - position.y()) / radius();
    const double length = std::hypot(x, y);
    if (length > 1.0) {
        x /= length;
        y /= length;
    }
}

void ColorWheelWidget::setPoint(double x, double y)
{
    if (std::abs(x - x_) < 1e-12 && std::abs(y - y_) < 1e-12)
        return;
    x_ = x;
    y_ = y;
    update();
}

void ColorWheelWidget::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QPointF c = center();
    const double r = radius();
    // Le tinte: rosso a destra, verde a 120° e blu a 240° (come i tre assi della correzione), poi verso il bianco al centro.
    QConicalGradient hues(c, 0.0);
    hues.setColorAt(0.0, QColor(255, 60, 60));
    hues.setColorAt(1.0 / 6.0, QColor(255, 235, 60));
    hues.setColorAt(2.0 / 6.0, QColor(60, 230, 60));
    hues.setColorAt(3.0 / 6.0, QColor(60, 235, 235));
    hues.setColorAt(4.0 / 6.0, QColor(70, 90, 255));
    hues.setColorAt(5.0 / 6.0, QColor(240, 70, 240));
    hues.setColorAt(1.0, QColor(255, 60, 60));
    p.setPen(Qt::NoPen);
    p.setBrush(hues);
    p.drawEllipse(c, r, r);
    QRadialGradient fade(c, r);
    fade.setColorAt(0.0, QColor(128, 128, 128, 255));
    fade.setColorAt(1.0, QColor(128, 128, 128, 0));
    p.setBrush(fade);
    p.drawEllipse(c, r, r);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(palette().color(QPalette::Mid), 1.0));
    p.drawEllipse(c, r, r);
    // Il puntino.
    const QPointF dot = pointToPosition(x_, y_);
    p.setPen(QPen(QColor(15, 15, 15), 2.0));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(dot, 4.5, 4.5);
    p.setPen(QPen(QColor(250, 250, 250), 1.0));
    p.drawEllipse(dot, 4.5, 4.5);
}

void ColorWheelWidget::moveTo(const QPointF& position)
{
    double x = 0.0;
    double y = 0.0;
    positionToPoint(position, x, y);
    // Vicino al centro si aggancia: così si torna a «nessuna tinta» senza doppio clic.
    if (std::hypot(x, y) < 0.04)
        x = y = 0.0;
    x_ = x;
    y_ = y;
    update();
    if (onChanged)
        onChanged(x_, y_);
}

void ColorWheelWidget::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton)
        moveTo(event->position());
}

void ColorWheelWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (event->buttons() & Qt::LeftButton)
        moveTo(event->position());
}

void ColorWheelWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton)
        return;
    x_ = y_ = 0.0;
    update();
    if (onChanged)
        onChanged(0.0, 0.0);
}

}  // namespace editor::app
