#pragma once

#include "EditorCore/ScopeData.h"
#include "EditorCore/Transform.h"
#include "EditorCore/VideoDecoder.h"

#include <QtGui/QImage>
#include <QtWidgets/QWidget>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QComboBox;
class QTimer;

namespace editor::app {

class ScopeCanvas;

// Gli scope del colore nella sezione «Colore» di Proprietà: due scope uno sopra l'altro, ognuno col suo menu (forma d'onda, parade
// RGB, vettorscopio, istogramma). Misurano il pezzo che si sta correggendo, dopo la correzione colore, senza quello che lo copre:
// `source` dà il fotogramma del pezzo (BGRA, come nel monitor) e la sua trasformazione sul cursore. Si aggiornano da soli finché sono
// visibili (circa 15 volte al secondo) e solo se il fotogramma o la correzione sono cambiati. Il progetto non usa moc: callback.
class ScopePanel : public QWidget
{
public:
    explicit ScopePanel(QWidget* parent = nullptr);
    ~ScopePanel() override;

    struct Source
    {
        std::shared_ptr<const core::VideoFrame> frame;
        core::Transform transform;
    };
    // Chi dà il pezzo misurato (nullopt/senza fotogramma = niente da misurare).
    std::function<std::optional<Source>()> source;

    // Rilegge `source` e, se qualcosa è cambiato (o con `force`), ricalcola e ridisegna.
    void refresh(bool force = false);

    void setKinds(core::ScopeKind first, core::ScopeKind second);
    core::ScopeKind kind(int index) const;
    // I dati dell'ultima misura e le immagini disegnate (per le prove).
    const core::ScopeData& data() const { return data_; }
    QImage rendered(int index) const;
    // Quante misure si sono fatte (per le prove: senza cambiamenti non aumenta).
    int measureCount() const { return measures_; }

    QSize sizeHint() const override;

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    ScopeCanvas* canvas_[2] = {nullptr, nullptr};
    QComboBox* combo_[2] = {nullptr, nullptr};
    QTimer* timer_ = nullptr;
    core::ScopeData data_;
    std::shared_ptr<const core::VideoFrame> lastFrame_;
    core::Transform lastTransform_;
    bool hasLast_ = false;
    int measures_ = 0;
};

}  // namespace editor::app
