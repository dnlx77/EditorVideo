#pragma once

#include "EditorCore/ScopeData.h"

#include <QtCore/QSize>
#include <QtGui/QImage>

namespace editor::app {

// Disegna uno scope (ScopeData già calcolato) in un'immagine di `size` pixel: sfondo nero, punti luminosi più forti dove i
// pixel sono tanti, e la griglia (tacche a 0/25/50/75/100% per forma d'onda, parade e istogramma; cerchio, assi, bersagli
// R/Mg/B/Cy/G/Yl e linea della pelle per il vettorscopio). Senza dati (width 0) è solo lo sfondo con la griglia.
QImage renderScope(const core::ScopeData& data, core::ScopeKind kind, QSize size);

// Il nome mostrato nel menu a tendina.
QString scopeKindName(core::ScopeKind kind);

}  // namespace editor::app
