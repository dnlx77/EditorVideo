#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace editor::core {

// Le curve RGB di un pezzo: quattro curve (master, rosso, verde, blu) sul valore dello schermo (0..1 in entrata e in uscita),
// dopo la LUT e il resto della correzione. Ogni curva è una lista di punti (x, y) con x crescente; fra i punti la curva è una
// spline cubica che non esce dai valori dei punti (nessun rimbalzo); prima del primo e dopo l'ultimo punto resta piatta. Una curva
// vuota è la diagonale (nessuna correzione); i punti sono quelli scelti, estremi compresi (si può alzare il nero e abbassare il bianco).
struct CurvePoint
{
    double x = 0.0;
    double y = 0.0;
    bool operator==(const CurvePoint&) const = default;
};
using Curve = std::vector<CurvePoint>;

enum class CurveChannel : int
{
    Master,
    Red,
    Green,
    Blue,
};
inline constexpr int kCurveCount = 4;
inline constexpr std::size_t kMaxCurvePoints = 16;
inline constexpr double kMinCurveGap = 0.005;  // distanza minima fra due punti in x

struct ColorCurves
{
    std::array<Curve, kCurveCount> curve;

    Curve& of(CurveChannel c) { return curve[static_cast<std::size_t>(c)]; }
    const Curve& of(CurveChannel c) const { return curve[static_cast<std::size_t>(c)]; }
    bool operator==(const ColorCurves&) const = default;
    // true se nessuna curva cambia niente (tutte vuote).
    bool neutral() const;
};

// La curva a posto: x e y in 0..1 (valori non numerici scartati), ordinata per x, punti troppo vicini fusi (resta il primo), al massimo
// kMaxCurvePoints; la diagonale (0,0)-(1,1) con i soli due estremi diventa vuota.
Curve normalizedCurve(Curve curve);
ColorCurves normalizedCurves(ColorCurves curves);

// Il valore della curva in x (0..1), limitato a 0..1; la curva vuota è x.
double evaluateCurve(const Curve& curve, double x);

// La correzione di ogni valore a 8 bit, per canale (rosso, verde, blu): la curva del canale e poi quella master, come numeri 0..1.
// `table[c][v]` è il risultato per il valore v/255 del canale c.
using CurveTables = std::array<std::array<float, 256>, 3>;
CurveTables curveTables(const ColorCurves& curves);

// I nomi dei canali in italiano ("Master", "Rosso", "Verde", "Blu").
const char* curveChannelName(CurveChannel channel);

}  // namespace editor::core
