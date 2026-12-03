#include "EditorCore/ScopeData.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace editor::core;

namespace {

// Immagine BGRA piena di un solo colore.
std::vector<std::uint8_t> solid(int w, int h, int r, int g, int b)
{
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
    for (std::size_t i = 0; i < px.size(); i += 4) {
        px[i] = static_cast<std::uint8_t>(b);
        px[i + 1] = static_cast<std::uint8_t>(g);
        px[i + 2] = static_cast<std::uint8_t>(r);
        px[i + 3] = 255;
    }
    return px;
}

// Rampa di grigi orizzontale: la colonna x vale x * 255 / (w - 1).
std::vector<std::uint8_t> grayRamp(int w, int h)
{
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const auto v = static_cast<std::uint8_t>(x * 255 / (w - 1));
            std::uint8_t* p = &px[(static_cast<std::size_t>(y) * w + x) * 4];
            p[0] = p[1] = p[2] = v;
            p[3] = 255;
        }
    return px;
}

int binOf(double c) { return std::clamp(static_cast<int>(std::floor(c * 255.0 + 128.5 + 1e-4)), 0, 255); }

}  // namespace

TEST(ScopeData, EmptyImageGivesEmptyData)
{
    const ScopeData none = computeScopes(nullptr, 0, 10, 10, PixelOrder::Bgra, true);
    EXPECT_EQ(none.width, 0);
    EXPECT_TRUE(none.waveform.empty());
    const std::vector<std::uint8_t> px = solid(4, 4, 1, 2, 3);
    EXPECT_EQ(computeScopes(px.data(), 16, 0, 4, PixelOrder::Bgra, true).width, 0);
    EXPECT_EQ(none.maxHistogram(), 0u);
}

TEST(ScopeData, GrayRampMakesADiagonalWaveformAndNoChroma)
{
    const int w = 256, h = 8;
    const std::vector<std::uint8_t> px = grayRamp(w, h);
    const ScopeData d = computeScopes(px.data(), w * 4, w, h, PixelOrder::Bgra, true);
    ASSERT_EQ(d.width, w);
    for (int x = 0; x < w; ++x) {
        // colonna x: tutti gli 8 pixel al livello x, nessun altro
        EXPECT_EQ(d.waveform[static_cast<std::size_t>(x) * 256 + x], static_cast<std::uint32_t>(h)) << x;
        EXPECT_EQ(d.parade[0][static_cast<std::size_t>(x) * 256 + x], static_cast<std::uint32_t>(h));
        EXPECT_EQ(d.parade[1][static_cast<std::size_t>(x) * 256 + x], static_cast<std::uint32_t>(h));
        EXPECT_EQ(d.parade[2][static_cast<std::size_t>(x) * 256 + x], static_cast<std::uint32_t>(h));
    }
    // grigi: tutto il croma sul centro del vettorscopio (Cb = Cr = 0 -> bin 128)
    const std::size_t center = 128u * kVectorscopeSize + 128u;
    EXPECT_EQ(d.vectorscope[center], static_cast<std::uint32_t>(w * h));
    EXPECT_EQ(d.maxVectorscope(), static_cast<std::uint32_t>(w * h));
    // istogramma: ogni livello ha 8 pixel, uguale per R, G, B e luminanza
    for (int c = 0; c < 4; ++c)
        for (int v = 0; v < 256; ++v)
            EXPECT_EQ(d.histogram[c][v], static_cast<std::uint32_t>(h));
}

TEST(ScopeData, ParadeSeparatesChannelsAndHonoursPixelOrder)
{
    // Rosso puro: in BGRA il byte 2 è il rosso, in RGBA il byte 0.
    const std::vector<std::uint8_t> bgra = solid(4, 2, 255, 0, 0);
    const ScopeData a = computeScopes(bgra.data(), 16, 4, 2, PixelOrder::Bgra, true);
    EXPECT_EQ(a.histogram[0][255], 8u);
    EXPECT_EQ(a.histogram[1][0], 8u);
    EXPECT_EQ(a.histogram[2][0], 8u);
    // stessi byte letti come RGBA: ora il canale pieno è il blu
    const ScopeData b = computeScopes(bgra.data(), 16, 4, 2, PixelOrder::Rgba, true);
    EXPECT_EQ(b.histogram[2][255], 8u);
    EXPECT_EQ(b.histogram[0][0], 8u);
    // parade: il rosso a 255 in ogni colonna, e solo lì
    for (int x = 0; x < 4; ++x) {
        EXPECT_EQ(a.parade[0][static_cast<std::size_t>(x) * 256 + 255], 2u);
        EXPECT_EQ(a.parade[1][static_cast<std::size_t>(x) * 256 + 0], 2u);
    }
}

TEST(ScopeData, LumaUsesTheRequestedMatrix)
{
    const std::vector<std::uint8_t> px = solid(2, 2, 255, 0, 0);
    const ScopeData hd = computeScopes(px.data(), 8, 2, 2, PixelOrder::Bgra, true);
    const ScopeData sd = computeScopes(px.data(), 8, 2, 2, PixelOrder::Bgra, false);
    EXPECT_EQ(hd.histogram[3][static_cast<int>(std::lround(0.2126 * 255))], 4u);  // 54
    EXPECT_EQ(sd.histogram[3][static_cast<int>(std::lround(0.299 * 255))], 4u);   // 76
}

TEST(ScopeData, PrimariesLandInTheRightSectorsOfTheVectorscope)
{
    // Rosso in alto, blu a destra, verde in basso a sinistra, giallo a sinistra (come i bersagli del vettorscopio).
    const VectorscopePoint red = vectorscopePoint(255, 0, 0, true);
    EXPECT_GT(red.cr, 0.0);
    EXPECT_NEAR(red.cr, 0.5, 1e-9);  // il massimo di Cr
    const VectorscopePoint blue = vectorscopePoint(0, 0, 255, true);
    EXPECT_NEAR(blue.cb, 0.5, 1e-9);
    EXPECT_LT(blue.cr, 0.0);
    const VectorscopePoint green = vectorscopePoint(0, 255, 0, true);
    EXPECT_LT(green.cb, 0.0);
    EXPECT_LT(green.cr, 0.0);
    const VectorscopePoint yellow = vectorscopePoint(255, 255, 0, true);
    EXPECT_LT(yellow.cb, 0.0);
    EXPECT_GT(yellow.cr, 0.0);
    const VectorscopePoint gray = vectorscopePoint(100, 100, 100, true);
    EXPECT_NEAR(gray.cb, 0.0, 1e-9);
    EXPECT_NEAR(gray.cr, 0.0, 1e-9);
    // e il conteggio finisce proprio nel punto previsto
    const std::vector<std::uint8_t> px = solid(3, 3, 255, 0, 0);
    const ScopeData d = computeScopes(px.data(), 12, 3, 3, PixelOrder::Bgra, true);
    EXPECT_EQ(d.vectorscope[static_cast<std::size_t>(binOf(red.cr)) * kVectorscopeSize + binOf(red.cb)], 9u);
}

TEST(ScopeData, SkinToneLineAngleMatchesSkinColours)
{
    // Un colore pelle (r > g > b) cade vicino alla linea a 123 gradi.
    const VectorscopePoint skin = vectorscopePoint(224, 172, 140, true);
    const double angle = std::atan2(skin.cr, skin.cb) * 180.0 / 3.14159265358979323846;
    EXPECT_NEAR(angle, kSkinToneAngleDegrees, 12.0);
}

TEST(ScopeData, CountsAddUpToThePixelCount)
{
    const int w = 37, h = 19;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
    unsigned seed = 12345;
    for (auto& v : px) {
        seed = seed * 1664525u + 1013904223u;
        v = static_cast<std::uint8_t>(seed >> 24);
    }
    const ScopeData d = computeScopes(px.data(), w * 4, w, h, PixelOrder::Rgba, false);
    std::uint64_t waveSum = 0, vecSum = 0, paradeSum = 0;
    for (auto n : d.waveform)
        waveSum += n;
    for (auto n : d.vectorscope)
        vecSum += n;
    for (const auto& ch : d.parade)
        for (auto n : ch)
            paradeSum += n;
    EXPECT_EQ(waveSum, static_cast<std::uint64_t>(w) * h);
    EXPECT_EQ(vecSum, static_cast<std::uint64_t>(w) * h);
    EXPECT_EQ(paradeSum, static_cast<std::uint64_t>(w) * h * 3);
    for (int c = 0; c < 4; ++c) {
        std::uint64_t s = 0;
        for (auto n : d.histogram[c])
            s += n;
        EXPECT_EQ(s, static_cast<std::uint64_t>(w) * h);
    }
}

TEST(ScopeData, StrideBiggerThanWidthIsRespected)
{
    // righe con 8 byte di margine che non vanno contate
    const int w = 3, h = 2, stride = w * 4 + 8;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(stride) * h, 200);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            std::uint8_t* p = &px[static_cast<std::size_t>(y) * stride + x * 4];
            p[0] = 10;
            p[1] = 20;
            p[2] = 30;
            p[3] = 255;
        }
    const ScopeData d = computeScopes(px.data(), stride, w, h, PixelOrder::Bgra, true);
    EXPECT_EQ(d.histogram[2][10], 6u);  // blu
    EXPECT_EQ(d.histogram[1][20], 6u);
    EXPECT_EQ(d.histogram[0][30], 6u);  // rosso
}

TEST(ScopeData, DownscaleKeepsAspectAndAveragesBlocks)
{
    // 8x4 con metà sinistra nera e metà destra bianca, ridotta a 4 colonne -> 4x2
    const int w = 8, h = 4;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4, 255);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w / 2; ++x)
            for (int c = 0; c < 3; ++c)
                px[(static_cast<std::size_t>(y) * w + x) * 4 + c] = 0;
    std::vector<std::uint8_t> out;
    int ow = 0, oh = 0;
    scopeDownscale(px.data(), w * 4, w, h, 4, out, ow, oh);
    ASSERT_EQ(ow, 4);
    ASSERT_EQ(oh, 2);
    EXPECT_EQ(out[0], 0);
    EXPECT_EQ(out[(0 * 4 + 3) * 4], 255);
    // un'immagine già stretta non si tocca
    scopeDownscale(px.data(), w * 4, w, h, 100, out, ow, oh);
    EXPECT_EQ(ow, 8);
    EXPECT_EQ(oh, 4);
    EXPECT_EQ(out, px);
    // media vera: bianco e nero nello stesso blocco -> grigio medio
    scopeDownscale(px.data(), w * 4, w, h, 1, out, ow, oh);
    EXPECT_EQ(ow, 1);
    EXPECT_NEAR(out[0], 128, 1);
}
