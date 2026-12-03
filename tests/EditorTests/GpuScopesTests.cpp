#include "EditorCore/GpuDevice.h"
#include "EditorCore/GpuScopes.h"
#include "EditorCore/ScopeData.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace editor::core;

namespace {

// Con `allowSoftware`: in CI non c'è una GPU vera e lo shader gira sul rasterizzatore software (WARP).
std::unique_ptr<GpuDevice> makeDevice()
{
    std::string error;
    std::unique_ptr<GpuDevice> device = GpuDevice::create(true, &error);
    if (!device)
        std::cout << "[gpu] nessun dispositivo: " << error << std::endl;
    return device;
}

using Image = std::vector<std::uint8_t>;  // BGRA, riga = w * 4 byte

Image noise(int w, int h, unsigned seed)
{
    Image px(static_cast<std::size_t>(w) * h * 4);
    for (std::size_t i = 0; i < px.size(); i += 4) {
        for (int c = 0; c < 3; ++c) {
            seed = seed * 1664525u + 1013904223u;
            px[i + c] = static_cast<std::uint8_t>(seed >> 24);
        }
        px[i + 3] = 255;
    }
    return px;
}

// Barre di colore (grigi, primari e secondari) e una rampa: i valori che gli scope devono distinguere.
Image bars(int w, int h)
{
    static const int colors[8][3] = {{255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0}, {255, 0, 255}, {255, 0, 0}, {0, 0, 255}, {0, 0, 0}};
    Image px(static_cast<std::size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            std::uint8_t* p = &px[(static_cast<std::size_t>(y) * w + x) * 4];
            if (y < h / 2) {
                const int* c = colors[x * 8 / w];
                p[2] = static_cast<std::uint8_t>(c[0]);
                p[1] = static_cast<std::uint8_t>(c[1]);
                p[0] = static_cast<std::uint8_t>(c[2]);
            } else {
                p[0] = p[1] = p[2] = static_cast<std::uint8_t>(x * 255 / (w - 1));
            }
            p[3] = 255;
        }
    return px;
}

std::uint64_t distance(const std::vector<std::uint32_t>& a, const std::vector<std::uint32_t>& b)
{
    EXPECT_EQ(a.size(), b.size());
    std::uint64_t sum = 0;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
        sum += a[i] > b[i] ? a[i] - b[i] : b[i] - a[i];
    return sum;
}

// Il confronto: R, G, B (istogramma e parade) uguali al conteggio; la luminanza e il croma possono spostarsi di un livello per qualche pixel
// (arrotondamento in float della GPU), quindi si ammette una piccola differenza (al massimo lo 0,5% dei pixel).
void expectSame(GpuScopes& gpu, const Image& px, int w, int h, bool bt709, const char* what)
{
    ScopeData cpu = computeScopes(px.data(), w * 4, w, h, PixelOrder::Bgra, bt709);
    ScopeData got;
    ASSERT_TRUE(gpu.compute(px.data(), w * 4, w, h, bt709, got)) << what;
    EXPECT_EQ(got.width, w) << what;
    EXPECT_EQ(got.height, h) << what;
    EXPECT_EQ(got.bt709, bt709) << what;
    for (int c = 0; c < 3; ++c) {
        EXPECT_EQ(got.histogram[static_cast<std::size_t>(c)], cpu.histogram[static_cast<std::size_t>(c)]) << what << " istogramma canale " << c;
        EXPECT_EQ(got.parade[static_cast<std::size_t>(c)], cpu.parade[static_cast<std::size_t>(c)]) << what << " parade canale " << c;
    }
    const std::uint64_t pixels = static_cast<std::uint64_t>(w) * h;
    std::uint64_t lumaDiff = 0;
    for (int v = 0; v < kScopeLevels; ++v) {
        const auto a = got.histogram[3][static_cast<std::size_t>(v)], b = cpu.histogram[3][static_cast<std::size_t>(v)];
        lumaDiff += a > b ? a - b : b - a;
    }
    EXPECT_LE(lumaDiff, pixels / 100 * 2 + 2) << what << " istogramma della luminanza";  // (ogni pixel spostato conta 2)
    EXPECT_LE(distance(got.waveform, cpu.waveform), pixels / 100 * 2 + 2) << what << " forma d'onda";
    // Vettorscopio: stessa griglia 256 x 256; qualche punto può cadere nel bin accanto per l'arrotondamento in float.
    EXPECT_LE(distance(got.vectorscope, cpu.vectorscope), pixels / 100 * 2 + 2) << what << " vettorscopio";
    EXPECT_EQ(got.vectorscope.size(), cpu.vectorscope.size()) << what;
}

}  // namespace

TEST(GpuScopes, MatchesTheCpuReference)
{
    const auto device = makeDevice();
    if (!device)
        GTEST_SKIP() << "nessun dispositivo D3D11 in questo ambiente";
    const std::unique_ptr<GpuScopes> gpu = GpuScopes::create(*device);
    ASSERT_NE(gpu, nullptr);
    expectSame(*gpu, bars(160, 90), 160, 90, true, "barre HD");
    expectSame(*gpu, bars(160, 90), 160, 90, false, "barre SD");
    expectSame(*gpu, noise(97, 53, 7), 97, 53, true, "rumore 97x53 (misure dispari)");
    expectSame(*gpu, noise(480, 270, 99), 480, 270, false, "rumore 480x270");
    // Stessa istanza, misure diverse e di nuovo la prima: le risorse si rifanno e i contatori ripartono da zero.
    expectSame(*gpu, noise(33, 17, 3), 33, 17, true, "rumore 33x17");
    expectSame(*gpu, bars(160, 90), 160, 90, true, "barre HD ancora");
}

TEST(GpuScopes, RejectsBadInput)
{
    const auto device = makeDevice();
    if (!device)
        GTEST_SKIP() << "nessun dispositivo D3D11 in questo ambiente";
    const std::unique_ptr<GpuScopes> gpu = GpuScopes::create(*device);
    ASSERT_NE(gpu, nullptr);
    ScopeData out;
    const Image px = bars(16, 16);
    EXPECT_FALSE(gpu->compute(nullptr, 64, 16, 16, true, out));
    EXPECT_FALSE(gpu->compute(px.data(), 64, 0, 16, true, out));
    EXPECT_FALSE(gpu->compute(px.data(), 10, 16, 16, true, out));  // la riga è più corta della larghezza
    EXPECT_FALSE(gpu->compute(px.data(), 64, 5000, 1, true, out));
    EXPECT_EQ(out.width, 0);
}

TEST(GpuScopes, VectorscopeGraysSitAtTheCenterAndRedAtItsBin)
{
    const auto device = makeDevice();
    if (!device)
        GTEST_SKIP() << "nessun dispositivo D3D11 in questo ambiente";
    const std::unique_ptr<GpuScopes> gpu = GpuScopes::create(*device);
    ASSERT_NE(gpu, nullptr);
    const int w = 48, h = 32;
    // Grigio uniforme: tutto nel bin centrale (128, 128), con entrambe le matrici.
    Image gray(static_cast<std::size_t>(w) * h * 4, 90);
    for (bool bt709 : {true, false}) {
        ScopeData out;
        ASSERT_TRUE(gpu->compute(gray.data(), w * 4, w, h, bt709, out));
        EXPECT_EQ(out.vectorscope[128u * kVectorscopeSize + 128u], static_cast<std::uint32_t>(w * h)) << bt709;
    }
    // Rosso puro: nel bin della CPU (Cr massimo).
    Image red(static_cast<std::size_t>(w) * h * 4, 0);
    for (std::size_t i = 0; i < red.size(); i += 4) {
        red[i + 2] = 255;
        red[i + 3] = 255;
    }
    const ScopeData cpu = computeScopes(red.data(), w * 4, w, h, PixelOrder::Bgra, true);
    ScopeData out;
    ASSERT_TRUE(gpu->compute(red.data(), w * 4, w, h, true, out));
    EXPECT_EQ(out.vectorscope, cpu.vectorscope);
}
