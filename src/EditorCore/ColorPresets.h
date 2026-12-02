#pragma once

#include "EditorCore/Transform.h"

#include <string>
#include <vector>

namespace editor::core {

// Azzera tutta la correzione colore di `t` (valori, ruote, LUT e curve) senza toccare scala, posizione, rotazione, ritaglio, specchio
// e opacità.
void resetColor(Transform& t);

// Un look pronto: un nome e i valori della correzione colore.
struct ColorPreset
{
    std::string name;
    Transform values;  // solo i campi del colore sono usati
};

// I preset in ordine di menu.
const std::vector<ColorPreset>& colorPresets();

// Mette il preset `index` su `t`: la correzione colore di `t` (anche LUT e curve) è sostituita da quella del preset; il resto di `t`
// non cambia. Indice fuori dai limiti: non fa niente.
void applyColorPreset(Transform& t, std::size_t index);

}  // namespace editor::core
