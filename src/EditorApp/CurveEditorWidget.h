#pragma once

#include "EditorCore/ColorCurves.h"

#include <QtWidgets/QWidget>

#include <functional>

namespace editor::app {

// L'editor delle curve RGB nel pannello Proprietà: un quadrato con la curva del canale scelto (master, rosso, verde, blu). Clic nel
// vuoto aggiunge un punto (e lo si trascina), trascinare un punto lo sposta, doppio clic o clic destro su un punto lo toglie (non gli
// estremi, che si spostano solo in verticale). Il progetto non usa moc: callback std::function. `onChanged` parte a ogni modifica fatta
// col mouse, con tutte e quattro le curve; mentre si trascina i valori che arrivano da fuori (`setCurves`) si ignorano.
class CurveEditorWidget : public QWidget
{
public:
    explicit CurveEditorWidget(QWidget* parent = nullptr);

    void setCurves(const core::ColorCurves& curves);
    const core::ColorCurves& curves() const { return curves_; }
    void setChannel(core::CurveChannel channel);
    core::CurveChannel channel() const { return channel_; }
    // Toglie tutti i punti della curva scelta (torna la diagonale) e lo comunica.
    void resetCurrent();

    // Dove sta sul widget il punto (x, y) della curva (y verso l'alto) e il punto di una posizione del mouse: servono anche ai test.
    QPointF pointToPosition(double x, double y) const;
    void positionToPoint(const QPointF& position, double& x, double& y) const;

    std::function<void(const core::ColorCurves&)> onChanged;

    QSize sizeHint() const override { return QSize(200, 200); }
    QSize minimumSizeHint() const override { return QSize(120, 120); }

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    core::Curve& current() { return curves_.of(channel_); }
    const core::Curve& current() const { return curves_.of(channel_); }
    QRectF plot() const;
    // I punti da mostrare: quelli della curva, o i due estremi se è vuota.
    core::Curve shownPoints() const;
    int pointAt(const QPointF& position) const;
    bool isEndpoint(const core::Curve& curve, int index) const;
    void removePoint(int index);
    void emitChanged();

    core::ColorCurves curves_;
    core::CurveChannel channel_ = core::CurveChannel::Master;
    int dragIndex_ = -1;
    bool dragFixedX_ = false;
};

}  // namespace editor::app
