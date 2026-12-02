#pragma once

#include "EditorCore/CubeLut.h"
#include "EditorCore/Transform.h"

#include <array>
#include <cstdint>
#include <memory>

namespace editor::core {

// Ordine dei canali nei pixel a 4 byte: BGRA (fotogrammi dell'anteprima, QImage::Format_RGB32) o RGBA (la composizione
// per l'esportazione). Il quarto byte non si tocca.
enum class PixelOrder
{
    Bgra,
    Rgba
};

// I numeri della correzione colore di una Transform, uguali per la versione CPU (questo file) e per lo shader della GPU, che
// deve dare lo stesso risultato. Sono pochi e non dipendono dal fotogramma.
struct ColorGains
{
    // Moltiplicatori della luce lineare per canale (esposizione 2^EV per il bilanciamento del bianco: temperatura e tinta).
    double red = 1.0;
    double green = 1.0;
    double blue = 1.0;
    double contrast = 1.0;    // fattore attorno al grigio medio (0.5, nello spazio dei valori dello schermo)
    double saturation = 1.0;  // 0 = bianco e nero, 1 = com'è, 2 = doppio
    // Toni, dopo il contrasto e per canale (rosso, verde, blu), sul valore y dello schermo (0..1):
    //   1. luci e ombre: y += 0.14 * (ombre * peso ombre(y) + luci * peso luci(y)), con pesi a campana (picco 1 a un terzo e a due terzi);
    //   2. lift: y += lift * (1 - y);   3. gain: y *= gain;   4. gamma: y = y ^ gammaExp.
    double shadows = 0.0;     // -1..1
    double highlights = 0.0;  // -1..1
    std::array<double, 3> lift{0.0, 0.0, 0.0};
    std::array<double, 3> gain{1.0, 1.0, 1.0};
    std::array<double, 3> gammaExp{1.0, 1.0, 1.0};
};

// I due pesi a campana di luci e ombre (picco 1): l'ombra in basso, la luce in alto; 0 ai due estremi del tono.
inline double shadowWeight(double y) { return 6.75 * y * (1.0 - y) * (1.0 - y); }
inline double highlightWeight(double y) { return 6.75 * y * y * (1.0 - y); }
inline constexpr double kToneStrength = 0.14;
// Dai valori di `t` (normalizzati): vedi i commenti di Transform per il significato e i limiti.
ColorGains colorGains(const Transform& t);

// La correzione precalcolata per pixel a 8 bit: una tabella da 256 valori per canale (esposizione e bilanciamento del bianco
// sulla luce lineare, poi nello spazio dello schermo, sRGB: contrasto, luci e ombre, lift, gain e gamma) e la saturazione sulla
// luminanza BT.709. Le tabelle sono indicizzate per posizione del byte nel pixel (0, 1, 2), quindi vale per BGRA e RGBA.
struct ColorLut
{
    std::array<std::array<std::uint8_t, 256>, 3> table{};
    int saturation = 256;  // 256 = invariata
    bool active = false;   // false: niente da fare (tutte le correzioni neutre)
    // La LUT .cube (dopo saturazione e il resto), se la trasformazione ne ha una che si legge, e quanto vale (0..256).
    std::shared_ptr<const CubeLut> cube;
    int cubeIntensity = 256;
    // Le curve RGB (alla fine, dopo la LUT): una tabella per posizione del byte.
    bool hasCurves = false;
    std::array<std::array<std::uint8_t, 256>, 3> curves{};

    ColorLut() = default;
    ColorLut(const Transform& t, PixelOrder order);

    // Corregge un pixel (3 byte).
    void apply(std::uint8_t* px) const
    {
        int a = table[0][px[0]];
        int b = table[1][px[1]];
        int c = table[2][px[2]];
        if (saturation != 256) {
            // Luminanza BT.709: la posizione di rosso e blu cambia, ma i pesi seguono il canale giusto (vedi lumaWeight).
            const int luma = (a * weight[0] + b * weight[1] + c * weight[2] + 128) >> 8;
            a = clampByte(luma + (((a - luma) * saturation) >> 8));
            b = clampByte(luma + (((b - luma) * saturation) >> 8));
            c = clampByte(luma + (((c - luma) * saturation) >> 8));
        }
        if (cube != nullptr)
            applyCube(a, b, c);
        if (hasCurves) {
            a = curves[0][static_cast<std::size_t>(a)];
            b = curves[1][static_cast<std::size_t>(b)];
            c = curves[2][static_cast<std::size_t>(c)];
        }
        px[0] = static_cast<std::uint8_t>(a);
        px[1] = static_cast<std::uint8_t>(b);
        px[2] = static_cast<std::uint8_t>(c);
    }

private:
    // La LUT .cube su un pixel (valori 0..255 nella posizione del byte): trilineare, mescolata con l'originale per l'intensità.
    void applyCube(int& a, int& b, int& c) const;

    std::array<int, 3> weight{54, 183, 19};  // somma 256
    std::array<int, 3> colorOf{0, 1, 2};     // per ogni posizione del byte: 0 rosso, 1 verde, 2 blu
    static std::uint8_t clampByte(int v) { return static_cast<std::uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); }
};

// Corregge `image` (BGRA o RGBA, w x h, `stride` byte per riga) sul posto. Non fa niente senza correzione.
void applyColorCorrection(std::uint8_t* pixels, int stride, int width, int height, PixelOrder order, const Transform& t);

}  // namespace editor::core
