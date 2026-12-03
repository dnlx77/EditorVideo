#pragma once

#include "EditorCore/GpuDevice.h"
#include "EditorCore/ScopeData.h"

#include <cstdint>
#include <memory>

namespace editor::core {

// Gli scope del colore (istogramma, forma d'onda, parade e vettorscopio) calcolati sulla scheda video (compute shader Direct3D 11): stessi numeri di computeScopes (la versione CPU,
// il riferimento), salvo qualche livello di luminanza che può differire di uno su un pixel (arrotondamento in float invece che in
// double). Servono a non pesare sulla CPU durante la riproduzione. Solo Windows: altrove create() dà sempre nullptr.
// Non è thread-safe (usa il contesto immediato del dispositivo, un thread alla volta). `device` deve vivere più a lungo.
class GpuScopes
{
public:
    // nullptr se non si riesce (niente D3D11, shader che non compila).
    static std::unique_ptr<GpuScopes> create(GpuDevice& device);
    ~GpuScopes();
    GpuScopes(const GpuScopes&) = delete;
    GpuScopes& operator=(const GpuScopes&) = delete;

    // Misura `pixels` (BGRA a 8 bit, `stride` byte per riga; larghezza al massimo 4096): riempie in `out` width, height, bt709,
    // waveform, parade, vectorscope e histogram. false se la GPU non ce la fa
    // (allora si usa computeScopes).
    bool compute(const std::uint8_t* pixels, int stride, int width, int height, bool bt709, ScopeData& out);

    struct Impl;

private:
    GpuScopes();
    std::unique_ptr<Impl> impl_;
};

}  // namespace editor::core
