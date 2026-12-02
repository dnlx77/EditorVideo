#include "EditorCore/ColorCorrection.h"
#include "EditorCore/Compositor.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <vector>

using namespace editor::core;

namespace {

// Un pixel BGRA corretto con `t`.
std::array<int, 3> corrected(std::array<int, 3> bgr, const Transform& t, PixelOrder order = PixelOrder::Bgra)
{
    std::uint8_t px[4] = {static_cast<std::uint8_t>(bgr[0]), static_cast<std::uint8_t>(bgr[1]), static_cast<std::uint8_t>(bgr[2]), 255};
    applyColorCorrection(px, 4, 1, 1, order, t);
    EXPECT_EQ(px[3], 255);  // il quarto byte non si tocca
    return {px[0], px[1], px[2]};
}

}  // namespace

TEST(ColorCorrection, NeutralLeavesPixelsAlone)
{
    EXPECT_EQ(corrected({10, 120, 250}, Transform{}), (std::array<int, 3>{10, 120, 250}));
    EXPECT_FALSE(ColorLut(Transform{}, PixelOrder::Bgra).active);
}

TEST(ColorCorrection, ExposureWorksOnLinearLight)
{
    Transform t;
    t.exposure = 1.0;  // il doppio della luce: grigio 128 (sRGB) -> ~176
    const auto up = corrected({128, 128, 128}, t);
    EXPECT_NEAR(up[0], 176, 1);
    EXPECT_EQ(up[0], up[1]);
    EXPECT_EQ(up[1], up[2]);
    t.exposure = -1.0;  // la metà: -> ~92
    EXPECT_NEAR(corrected({128, 128, 128}, t)[0], 92, 1);
    // Nero e bianco restano ai loro estremi (il bianco non può salire).
    t.exposure = 1.0;
    EXPECT_EQ(corrected({0, 0, 0}, t)[0], 0);
    EXPECT_EQ(corrected({255, 255, 255}, t)[0], 255);
}

TEST(ColorCorrection, ContrastPivotsOnMidGray)
{
    Transform t;
    t.contrast = -1.0;  // tutto grigio medio
    EXPECT_EQ(corrected({0, 255, 40}, t), (std::array<int, 3>{128, 128, 128}));
    t.contrast = 1.0;
    const auto c = corrected({64, 128, 200}, t);
    EXPECT_EQ(c[0], 0);          // scuri più scuri
    EXPECT_NEAR(c[1], 128, 2);   // il grigio medio resta
    EXPECT_EQ(c[2], 255);        // chiari più chiari
}

TEST(ColorCorrection, SaturationBlendsWithLuma)
{
    Transform t;
    t.saturation = -1.0;  // bianco e nero: il rosso puro (BGR 0,0,255) diventa grigio della sua luminanza (~54)
    const auto gray = corrected({0, 0, 255}, t);
    EXPECT_EQ(gray[0], gray[1]);
    EXPECT_EQ(gray[1], gray[2]);
    EXPECT_NEAR(gray[0], 54, 1);
    t.saturation = 1.0;  // i grigi restano grigi, i colori si allontanano dal grigio
    const auto same = corrected({90, 90, 90}, t);
    EXPECT_EQ(same[0], same[2]);
    const auto vivid = corrected({100, 120, 160}, t);
    EXPECT_LT(vivid[0], 100);
    EXPECT_GT(vivid[2], 160);
}

TEST(ColorCorrection, TemperatureAndTintDependOnChannelOrder)
{
    Transform t;
    t.temperature = 1.0;  // più calda: più rosso, meno blu
    const auto bgra = corrected({128, 128, 128}, t, PixelOrder::Bgra);  // [blu, verde, rosso]
    EXPECT_LT(bgra[0], 128);
    EXPECT_EQ(bgra[1], 128);
    EXPECT_GT(bgra[2], 128);
    const auto rgba = corrected({128, 128, 128}, t, PixelOrder::Rgba);  // [rosso, verde, blu]
    EXPECT_GT(rgba[0], 128);
    EXPECT_LT(rgba[2], 128);
    EXPECT_EQ(rgba[0], bgra[2]);  // lo stesso risultato, con i canali al loro posto
    t = Transform{};
    t.tint = 1.0;  // verso il magenta: meno verde
    const auto magenta = corrected({128, 128, 128}, t);
    EXPECT_LT(magenta[1], 128);
    EXPECT_EQ(magenta[0], 128);
    EXPECT_EQ(magenta[2], 128);
}

TEST(ColorCorrection, ShadowsAndHighlightsMoveTheirOwnTones)
{
    Transform t;
    t.shadows = 1.0;
    EXPECT_EQ(corrected({0, 0, 0}, t)[0], 0);        // nero e bianco non si muovono
    EXPECT_EQ(corrected({255, 255, 255}, t)[0], 255);
    const int dark = corrected({85, 85, 85}, t)[0];  // un terzo: il picco delle ombre, +0.14 = ~ +36
    EXPECT_NEAR(dark, 85 + 36, 2);
    EXPECT_NEAR(corrected({200, 200, 200}, t)[0], 200, 10);  // le luci cambiano poco
    t.shadows = -1.0;
    EXPECT_LT(corrected({85, 85, 85}, t)[0], 70);
    t = Transform{};
    t.highlights = 1.0;
    EXPECT_EQ(corrected({0, 0, 0}, t)[0], 0);
    EXPECT_EQ(corrected({255, 255, 255}, t)[0], 255);
    EXPECT_NEAR(corrected({170, 170, 170}, t)[0], 170 + 36, 2);  // due terzi: il picco delle luci
    EXPECT_NEAR(corrected({50, 50, 50}, t)[0], 50, 9);
}

TEST(ColorCorrection, LiftGammaGainLevelsKeepTheirAnchors)
{
    Transform t;
    t.lift.level = 1.0;  // le ombre salgono di un quarto: il nero va a 64, il bianco resta
    EXPECT_NEAR(corrected({0, 0, 0}, t)[0], 64, 1);
    EXPECT_EQ(corrected({255, 255, 255}, t)[0], 255);
    t = Transform{};
    t.gain.level = 1.0;  // la luce raddoppia: il nero resta, il mezzo (64 -> 128) sale
    EXPECT_EQ(corrected({0, 0, 0}, t)[0], 0);
    EXPECT_NEAR(corrected({64, 64, 64}, t)[0], 128, 1);
    EXPECT_EQ(corrected({200, 200, 200}, t)[0], 255);
    t = Transform{};
    t.gamma.level = 1.0;  // radice quadrata: nero e bianco restano, 64 -> ~128
    EXPECT_EQ(corrected({0, 0, 0}, t)[0], 0);
    EXPECT_EQ(corrected({255, 255, 255}, t)[0], 255);
    EXPECT_NEAR(corrected({64, 64, 64}, t)[0], 128, 1);
    t.gamma.level = -1.0;  // quadrato: 128 -> ~64
    EXPECT_NEAR(corrected({128, 128, 128}, t)[0], 64, 1);
}

TEST(ColorCorrection, WheelColorsTheRightChannelsForBothOrders)
{
    Transform t;
    t.lift.x = 1.0;  // rosso: il nero prende rosso (+0.125 = 32) e perde verde e blu (ma non va sotto lo zero)
    EXPECT_EQ(corrected({0, 0, 0}, t, PixelOrder::Bgra), (std::array<int, 3>{0, 0, 32}));
    EXPECT_EQ(corrected({0, 0, 0}, t, PixelOrder::Rgba), (std::array<int, 3>{32, 0, 0}));
    // Il bianco resta bianco con qualsiasi lift.
    EXPECT_EQ(corrected({255, 255, 255}, t), (std::array<int, 3>{255, 255, 255}));
    // Verso l'alto (y): giallo-verde, il verde sale e il blu scende; il rosso (asse a 0 gradi) resta fermo.
    t = Transform{};
    t.gain.y = 1.0;
    const auto up = corrected({100, 100, 100}, t, PixelOrder::Rgba);
    EXPECT_EQ(up[0], 100);
    EXPECT_GT(up[1], 100);
    EXPECT_LT(up[2], 100);
}

TEST(ColorCorrection, TonesLeaveNeutralGrayNeutralWithColorlessWheel)
{
    Transform t;
    t.shadows = 0.6;
    t.highlights = -0.4;
    t.gamma.level = 0.3;
    const auto px = corrected({90, 90, 90}, t);
    EXPECT_EQ(px[0], px[1]);
    EXPECT_EQ(px[1], px[2]);
}

TEST(ColorCorrection, CompositeLayerAppliesColorWithoutTouchingTheSource)
{
    constexpr int w = 64, h = 64;
    std::vector<std::uint8_t> source(w * h * 4, 255);
    for (int i = 0; i < w * h; ++i)
        source[i * 4] = source[i * 4 + 1] = source[i * 4 + 2] = 100;
    const std::vector<std::uint8_t> original = source;
    const BgraImage image{source.data(), w * 4, w, h};

    std::vector<std::uint8_t> plain(w * h * 4, 0);
    compositeLayer(plain.data(), w * 4, w, h, image, Transform{});
    EXPECT_EQ(plain[(32 * w + 32) * 4], 100);

    Transform t;
    t.exposure = 1.0;
    std::vector<std::uint8_t> brighter(w * h * 4, 0);
    compositeLayer(brighter.data(), w * 4, w, h, image, t);
    EXPECT_GT(brighter[(32 * w + 32) * 4], 100);
    EXPECT_EQ(brighter[(32 * w + 32) * 4], corrected({100, 100, 100}, t)[0]);
    EXPECT_EQ(source, original);  // il fotogramma originale non cambia (è condiviso con la cache)
}
