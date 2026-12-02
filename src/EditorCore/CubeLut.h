#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace editor::core {

// Una LUT colore del formato .cube (Adobe/Resolve): una tabella che dà un colore nuovo per ogni colore di partenza. Qui è sempre un
// cubo 3D `size` x `size` x `size` di terne rosso, verde, blu: i file con LUT_1D_SIZE (una curva per canale) si convertono in un
// cubo da kLut1dCubeSize lati (la curva fra due punti resta lineare, come nel cubo). I colori in ingresso e in uscita sono
// quelli dello schermo (sRGB 0..1, come nella correzione colore).
struct CubeLut
{
    int size = 0;                          // lati del cubo
    std::array<float, 3> domainMin{0.0f, 0.0f, 0.0f};  // il valore di ingresso che va al primo punto (DOMAIN_MIN)
    std::array<float, 3> domainMax{1.0f, 1.0f, 1.0f};  // e quello dell'ultimo (DOMAIN_MAX)
    std::vector<float> data;               // size^3 terne r, g, b; il rosso corre più veloce, poi il verde, poi il blu
    std::string title;

    // Il colore `rgb` (0..1, valori dello schermo) dopo la LUT, interpolato fra i punti del cubo (trilineare), nel risultato `out`
    // (non limitato a 0..1: una LUT può uscire dai limiti).
    void sample(const float rgb[3], float out[3]) const;
};

inline constexpr int kLut3dMaxSize = 129;  // i lati massimi di un cubo 3D (129^3 punti sono circa 50 MB di testo)
inline constexpr int kLut1dMaxSize = 65536;
inline constexpr int kLut1dCubeSize = 33;  // il cubo in cui si trasforma una LUT 1D

struct CubeLutResult
{
    std::shared_ptr<const CubeLut> lut;  // nullptr se il file non va
    std::string error;                   // in italiano, con la riga (vuoto se va)
};

// Legge un file .cube dal suo testo.
CubeLutResult parseCubeLut(std::string_view text);
// Lo stesso da un file (percorso in UTF-8): errore anche se non si apre o è troppo grande (oltre 100 MB).
CubeLutResult loadCubeLut(const std::string& utf8Path);

// La LUT del file, tenuta in memoria: la prima volta si legge, poi si riusa (e si rilegge se il file cambia, controllando al
// massimo una volta al secondo). nullptr se non si legge; il motivo in `error` se c'è. Si può chiamare da più thread.
std::shared_ptr<const CubeLut> cachedCubeLut(const std::string& utf8Path, std::string* error = nullptr);

// Un float in mezza precisione (IEEE 754 binary16), arrotondato: per caricare il cubo sulla GPU.
std::uint16_t floatToHalfBits(float value);

}  // namespace editor::core
