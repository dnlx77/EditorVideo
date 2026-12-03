#pragma once

#include "EditorCore/ColorCorrection.h"  // PixelOrder

#include <array>
#include <cstdint>
#include <vector>

namespace editor::core {

// Gli scope del colore (forma d'onda, parade RGB, vettorscopio, istogramma): i conteggi che poi si disegnano. Questa è la versione
// CPU, il riferimento: lo shader della GPU (passi successivi) deve dare gli stessi numeri.
//
// Si calcolano su un fotogramma piccolo (vedi scopeDownscale), già corretto: i pixel sono a 8 bit, BGRA o RGBA.

enum class ScopeKind
{
    Waveform,     // luminanza per colonna dell'immagine
    Parade,       // tre forme d'onda (R, G, B) affiancate
    Vectorscope,  // croma (Cb, Cr)
    Histogram     // R, G, B e luminanza
};

inline constexpr int kScopeLevels = 256;  // livelli di un canale (0..255)
inline constexpr int kVectorscopeSize = 256;  // il vettorscopio è una griglia 256 x 256 (Cb in orizzontale, Cr in verticale)
// La linea della pelle sul vettorscopio: angolo in gradi dall'asse +Cb (verso destra), in senso antiorario con Cr verso l'alto.
inline constexpr double kSkinToneAngleDegrees = 123.0;

struct ScopeData
{
    int width = 0;   // colonne dell'immagine misurata
    int height = 0;
    bool bt709 = true;  // matrice usata per luminanza e croma

    // Forma d'onda: waveform[colonna * 256 + livello] = quanti pixel di quella colonna hanno quella luminanza.
    std::vector<std::uint32_t> waveform;
    // Parade: lo stesso per ciascun canale (indice 0 = rosso, 1 = verde, 2 = blu, sempre in questo ordine, anche per BGRA).
    std::array<std::vector<std::uint32_t>, 3> parade;
    // Vettorscopio: vectorscope[cr * 256 + cb] = quanti pixel (Cb e Cr da -0.5..0.5 portati su 0..255, 128 = nessun colore: bin = floor(c * 255 + 128.5 + 1e-4)).
    std::vector<std::uint32_t> vectorscope;
    // Istogramma: 0 = rosso, 1 = verde, 2 = blu, 3 = luminanza; histogram[canale][livello].
    std::array<std::array<std::uint32_t, kScopeLevels>, 4> histogram{};

    // Il conteggio più alto di ciascuno (per scalare il disegno).
    std::uint32_t maxWaveform() const;
    std::uint32_t maxParade() const;
    std::uint32_t maxVectorscope() const;
    std::uint32_t maxHistogram() const;
};

// Misura `pixels` (4 byte per pixel, `stride` byte per riga). `bt709`: matrice BT.709 (HD) o BT.601 (SD) per luminanza e croma.
// Un'immagine vuota (o puntatore nullo) dà dati vuoti (width 0).
ScopeData computeScopes(const std::uint8_t* pixels, int stride, int width, int height, PixelOrder order, bool bt709);

// Riduce un'immagine a 4 byte per pixel a `targetWidth` colonne (mantiene le proporzioni, media a blocchi): così gli scope costano
// poco qualunque sia la risoluzione del fotogramma. Se è già più stretta resta com'è. `out` ha `stride` = nuova larghezza * 4.
void scopeDownscale(const std::uint8_t* pixels, int stride, int width, int height, int targetWidth, std::vector<std::uint8_t>& out,
                    int& outWidth, int& outHeight);

// Dove cade un colore (r, g, b 0..255) sul vettorscopio: x = Cb e y = Cr, normalizzati in -0.5..0.5 (per i bersagli R, G, B, Cy, Mg, Yl).
struct VectorscopePoint
{
    double cb = 0.0;
    double cr = 0.0;
};
VectorscopePoint vectorscopePoint(int r, int g, int b, bool bt709);

}  // namespace editor::core
