#include "EditorCore/CubeLut.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace editor::core;

namespace {

// Un cubo 3D di `n` lati scritto a mano: `f` dà l'uscita per ogni punto (r, g, b in 0..1).
template <typename F>
std::string cubeText(int n, F f, const std::string& header = {})
{
    std::ostringstream out;
    out << "# prova\nTITLE \"Prova\"\n" << header << "LUT_3D_SIZE " << n << "\n";
    for (int b = 0; b < n; ++b)
        for (int g = 0; g < n; ++g)
            for (int r = 0; r < n; ++r) {
                const float rgb[3] = {static_cast<float>(r) / (n - 1), static_cast<float>(g) / (n - 1), static_cast<float>(b) / (n - 1)};
                float o[3];
                f(rgb, o);
                out << o[0] << ' ' << o[1] << ' ' << o[2] << "\r\n";  // (a capo di Windows, come i file veri)
            }
    return out.str();
}

}  // namespace

TEST(CubeLut, IdentityCubeLeavesColorsAlone)
{
    const CubeLutResult r = parseCubeLut(cubeText(5, [](const float* in, float* out) { std::copy(in, in + 3, out); }));
    ASSERT_TRUE(r.lut) << r.error;
    EXPECT_EQ(r.lut->size, 5);
    EXPECT_EQ(r.lut->title, "Prova");
    for (const auto& c : {std::array<float, 3>{0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {0.3f, 0.6f, 0.9f}, {0.123f, 0.5f, 0.77f}}) {
        float out[3];
        r.lut->sample(c.data(), out);
        for (int i = 0; i < 3; ++i)
            EXPECT_NEAR(out[i], c[static_cast<std::size_t>(i)], 1e-5);
    }
}

TEST(CubeLut, ChannelOrderAndInterpolation)
{
    // Rosso e blu scambiati: serve il giusto ordine (il rosso corre più veloce) per avere (b, g, r).
    const CubeLutResult r = parseCubeLut(cubeText(3, [](const float* in, float* out) {
        out[0] = in[2];
        out[1] = in[1];
        out[2] = in[0];
    }));
    ASSERT_TRUE(r.lut) << r.error;
    float out[3];
    const float c[3] = {1.0f, 0.5f, 0.0f};
    r.lut->sample(c, out);
    EXPECT_NEAR(out[0], 0.0f, 1e-6);
    EXPECT_NEAR(out[1], 0.5f, 1e-6);
    EXPECT_NEAR(out[2], 1.0f, 1e-6);
    // Fra due punti: lineare (qui il verde è l'identità, il rosso in uscita vale il blu in ingresso).
    const float d[3] = {0.25f, 0.25f, 0.25f};
    r.lut->sample(d, out);
    EXPECT_NEAR(out[0], 0.25f, 1e-6);
}

TEST(CubeLut, DomainMapsInputAndClampsOutside)
{
    const CubeLutResult r = parseCubeLut(cubeText(2, [](const float* in, float* out) { std::copy(in, in + 3, out); },
                                                  "DOMAIN_MIN 0.2 0.2 0.2\nDOMAIN_MAX 0.6 0.6 0.6\n"));
    ASSERT_TRUE(r.lut) << r.error;
    float out[3];
    const float mid[3] = {0.4f, 0.4f, 0.4f};  // a metà del dominio
    r.lut->sample(mid, out);
    EXPECT_NEAR(out[0], 0.5f, 1e-6);
    const float under[3] = {0.0f, 0.0f, 0.0f};
    r.lut->sample(under, out);
    EXPECT_NEAR(out[0], 0.0f, 1e-6);
    const float over[3] = {1.0f, 1.0f, 1.0f};
    r.lut->sample(over, out);
    EXPECT_NEAR(out[1], 1.0f, 1e-6);
}

TEST(CubeLut, OneDimensionalBecomesCube)
{
    // Una curva a 4 punti per canale: il rosso si inverte, il verde resta, il blu è tutto a metà.
    std::ostringstream text;
    text << "LUT_1D_SIZE 4\n1 0 0.5\n0.6667 0.3333 0.5\n0.3333 0.6667 0.5\n0 1 0.5\n";
    const CubeLutResult r = parseCubeLut(text.str());
    ASSERT_TRUE(r.lut) << r.error;
    EXPECT_EQ(r.lut->size, kLut1dCubeSize);
    float out[3];
    const float a[3] = {0.0f, 1.0f, 0.2f};
    r.lut->sample(a, out);
    EXPECT_NEAR(out[0], 1.0f, 0.01);
    EXPECT_NEAR(out[1], 1.0f, 0.01);
    EXPECT_NEAR(out[2], 0.5f, 0.01);
    const float b[3] = {1.0f, 0.0f, 0.9f};
    r.lut->sample(b, out);
    EXPECT_NEAR(out[0], 0.0f, 0.01);
    EXPECT_NEAR(out[1], 0.0f, 0.01);
}

TEST(CubeLut, BrokenFilesGiveClearErrors)
{
    EXPECT_FALSE(parseCubeLut("").lut);
    EXPECT_NE(parseCubeLut("1 2 3\n").error.find("LUT_3D_SIZE"), std::string::npos);
    CubeLutResult r = parseCubeLut("LUT_3D_SIZE 2\n0 0 0\n1 1 1\n");  // ne mancano sei
    EXPECT_FALSE(r.lut);
    EXPECT_NE(r.error.find("8 righe"), std::string::npos);
    r = parseCubeLut("LUT_3D_SIZE 1\n0 0 0\n");
    EXPECT_FALSE(r.lut);
    r = parseCubeLut("LUT_3D_SIZE 500\n");
    EXPECT_FALSE(r.lut);
    r = parseCubeLut("LUT_3D_SIZE 2\n0 0 0\n0 0 x\n");
    EXPECT_FALSE(r.lut);
    EXPECT_NE(r.error.find("Riga 3"), std::string::npos) << r.error;
    r = parseCubeLut("LUT_3D_SIZE 2\nDOMAIN_MIN 1 1 1\nDOMAIN_MAX 0 0 0\n");
    EXPECT_FALSE(r.lut);
    r = parseCubeLut("LUT_3D_SIZE 2\nLUT_1D_SIZE 4\n");
    EXPECT_FALSE(r.lut);
}

TEST(CubeLut, UnknownKeywordsAreSkipped)
{
    const CubeLutResult r = parseCubeLut("LUT_3D_SIZE 2\nCOSA_NUOVA 12\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n");
    ASSERT_TRUE(r.lut) << r.error;
    EXPECT_EQ(r.lut->size, 2);
}

TEST(CubeLut, CacheReloadsWhenFileChangesAndFailsOnMissing)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "editorvideo-lut-test";
    std::filesystem::create_directories(dir);
    const std::string path = (dir / "prova.cube").string();
    {
        std::ofstream out(path, std::ios::binary);
        out << cubeText(2, [](const float* in, float* o) { std::copy(in, in + 3, o); });
    }
    std::string error;
    const auto first = cachedCubeLut(path, &error);
    ASSERT_TRUE(first) << error;
    EXPECT_EQ(cachedCubeLut(path), first);  // la stessa in memoria
    EXPECT_FALSE(cachedCubeLut((dir / "manca.cube").string(), &error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(cachedCubeLut("", &error));
    std::filesystem::remove_all(dir);
}

TEST(CubeLut, HalfFloatConversion)
{
    EXPECT_EQ(floatToHalfBits(0.0f), 0x0000);
    EXPECT_EQ(floatToHalfBits(1.0f), 0x3c00);
    EXPECT_EQ(floatToHalfBits(0.5f), 0x3800);
    EXPECT_EQ(floatToHalfBits(-2.0f), 0xc000);
    EXPECT_EQ(floatToHalfBits(65504.0f), 0x7bff);
    EXPECT_EQ(floatToHalfBits(1e9f), 0x7c00);               // fuori scala: infinito
    EXPECT_EQ(floatToHalfBits(0.00006103515625f), 0x0400);  // il più piccolo normale
    EXPECT_EQ(floatToHalfBits(0.000030517578125f), 0x0200); // un sub-normale
    EXPECT_EQ(floatToHalfBits(1.0f / 3.0f), 0x3555);
}
