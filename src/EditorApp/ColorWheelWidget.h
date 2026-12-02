#pragma once

#include <QtWidgets/QWidget>

#include <functional>

namespace editor::app {

// Una ruota colore del pannello Proprietà (lift, gamma, gain): un disco con tutte le tinte e un puntino. Il centro è «nessuna
// tinta»; più il puntino va verso il bordo più la tinta è forte (x verso destra = rosso, y verso l'alto: da 0 a 1 in ogni
// direzione, il punto resta dentro il disco). Si trascina il puntino; doppio clic lo riporta al centro. Il progetto non usa
// moc: callback std::function. `onChanged` parte a ogni movimento del mouse (non quando il valore lo cambia il programma).
class ColorWheelWidget : public QWidget
{
public:
    explicit ColorWheelWidget(QWidget* parent = nullptr);

    // Il punto mostrato (senza chiamare onChanged).
    void setPoint(double x, double y);
    double pointX() const { return x_; }
    double pointY() const { return y_; }
    // Dove cade il puntino sul widget per (x, y), e il punto per una posizione del mouse: servono anche ai test.
    QPointF pointToPosition(double x, double y) const;
    void positionToPoint(const QPointF& position, double& x, double& y) const;

    std::function<void(double x, double y)> onChanged;

    QSize sizeHint() const override { return QSize(kSize, kSize); }
    QSize minimumSizeHint() const override { return QSize(kSize, kSize); }

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    static constexpr int kSize = 64;
    void moveTo(const QPointF& position);
    QPointF center() const;
    double radius() const;

    double x_ = 0.0;
    double y_ = 0.0;
};

}  // namespace editor::app
