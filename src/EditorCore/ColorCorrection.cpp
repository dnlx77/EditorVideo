#include "EditorCore/ColorCorrection.h"

#include "EditorCore/ParallelFor.h"

#include <algorithm>
#include <cmath>

namespace editor::core {

namespace {

double srgbToLinear(double v)
{
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
}

double linearToSrgb(double v)
{
    v = std::clamp(v, 0.0, 1.0);
    return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
}

}  // namespace

ColorGains colorGains(const Transform& input)
{
    const Transform t = normalized(input);
    ColorGains g;
    const double exposure = std::pow(2.0, t.exposure);
    // Temperatura: positiva = più calda (più rosso, meno blu). Tinta: positiva = verso il magenta (meno verde).
    g.red = exposure * std::pow(2.0, 0.4 * t.temperature);
    g.blue = exposure * std::pow(2.0, -0.4 * t.temperature);
    g.green = exposure * std::pow(2.0, -0.3 * t.tint);
    // Contrasto: -1 = tutto grigio medio, 0 = com'è, +1 = quattro volte.
    g.contrast = t.contrast < 0.0 ? 1.0 + t.contrast : 1.0 + 3.0 * t.contrast;
    g.saturation = 1.0 + t.saturation;
    g.shadows = t.shadows;
    g.highlights = t.highlights;
    // Le tre ruote: per canale, il livello più metà della distanza del punto dall'asse di quel colore (rosso a destra, verde a
    // 120°, blu a 240°; le tre somme dei colori danno zero, quindi il grigio resta grigio).
    const auto channel = [](const ColorWheel& w, int c) {
        const double offset = c == 0 ? w.x : (c == 1 ? -0.5 * w.x + 0.8660254037844386 * w.y : -0.5 * w.x - 0.8660254037844386 * w.y);
        return w.level + 0.5 * offset;
    };
    for (int c = 0; c < 3; ++c) {
        g.lift[static_cast<std::size_t>(c)] = 0.25 * channel(t.lift, c);
        g.gain[static_cast<std::size_t>(c)] = std::pow(2.0, channel(t.gain, c));
        g.gammaExp[static_cast<std::size_t>(c)] = std::pow(2.0, -channel(t.gamma, c));
    }
    return g;
}

ColorLut::ColorLut(const Transform& t, PixelOrder order)
{
    const Transform n = normalized(t);
    colorOf = order == PixelOrder::Bgra ? std::array<int, 3>{2, 1, 0} : std::array<int, 3>{0, 1, 2};
    // La LUT: solo se c'è un file che si legge e vale qualcosa; il resto della correzione si decide senza.
    if (!n.lutFile.empty() && n.lutIntensity > 0.0) {
        cube = cachedCubeLut(n.lutFile);
        cubeIntensity = static_cast<int>(std::lround(n.lutIntensity * 256.0));
        if (cubeIntensity <= 0)
            cube = nullptr;
    }
    Transform grade = n;
    grade.lutFile.clear();
    grade.curves = ColorCurves{};
    hasCurves = !n.curves.neutral();
    active = grade.hasColorCorrection() || cube != nullptr || hasCurves;
    for (int c = 0; c < 3; ++c)
        for (int v = 0; v < 256; ++v)
            table[c][v] = static_cast<std::uint8_t>(v);
    if (hasCurves) {
        const CurveTables tables = curveTables(n.curves);
        for (int c = 0; c < 3; ++c)
            for (int v = 0; v < 256; ++v)
                curves[static_cast<std::size_t>(c)][static_cast<std::size_t>(v)] = static_cast<std::uint8_t>(
                    std::lround(tables[static_cast<std::size_t>(colorOf[static_cast<std::size_t>(c)])][static_cast<std::size_t>(v)] * 255.0f));
    }
    if (!grade.hasColorCorrection())
        return;
    const ColorGains g = colorGains(t);
    // Il guadagno di ogni posizione del byte: con BGRA la 0 è il blu, con RGBA il rosso.
    const double gain[3] = {order == PixelOrder::Bgra ? g.blue : g.red, g.green, order == PixelOrder::Bgra ? g.red : g.blue};
    // Gli indici dei canali di colore (0 rosso, 1 verde, 2 blu) di ogni posizione del byte.
    const int color[3] = {order == PixelOrder::Bgra ? 2 : 0, 1, order == PixelOrder::Bgra ? 0 : 2};
    for (int c = 0; c < 3; ++c) {
        const std::size_t k = static_cast<std::size_t>(color[c]);
        for (int v = 0; v < 256; ++v) {
            double y = linearToSrgb(srgbToLinear(v / 255.0) * gain[c]);
            y = std::clamp(0.5 + (y - 0.5) * g.contrast, 0.0, 1.0);
            y = std::clamp(y + kToneStrength * (g.shadows * shadowWeight(y) + g.highlights * highlightWeight(y)), 0.0, 1.0);
            y = std::clamp(y + g.lift[k] * (1.0 - y), 0.0, 1.0);
            y = std::clamp(y * g.gain[k], 0.0, 1.0);
            y = std::pow(y, g.gammaExp[k]);
            table[c][v] = static_cast<std::uint8_t>(std::lround(y * 255.0));
        }
    }
    saturation = static_cast<int>(std::lround(g.saturation * 256.0));
    // Pesi BT.709 (0.2126, 0.7152, 0.0722) sul rosso, verde e blu, secondo la posizione nel pixel; somma 256.
    const int red = 54, green = 183, blue = 19;
    weight = order == PixelOrder::Bgra ? std::array<int, 3>{blue, green, red} : std::array<int, 3>{red, green, blue};
}

void ColorLut::applyCube(int& a, int& b, int& c) const
{
    const int value[3] = {a, b, c};
    float in[3];
    for (int i = 0; i < 3; ++i)
        in[colorOf[static_cast<std::size_t>(i)]] = static_cast<float>(value[i]) * (1.0f / 255.0f);
    float out[3];
    cube->sample(in, out);
    const float k = static_cast<float>(cubeIntensity) * (1.0f / 256.0f);
    int result[3];
    for (int i = 0; i < 3; ++i) {
        const int color = colorOf[static_cast<std::size_t>(i)];
        const float mixed = in[color] + (std::clamp(out[color], 0.0f, 1.0f) - in[color]) * k;
        result[i] = static_cast<int>(std::lround(std::clamp(mixed, 0.0f, 1.0f) * 255.0f));
    }
    a = result[0];
    b = result[1];
    c = result[2];
}

void applyColorCorrection(std::uint8_t* pixels, int stride, int width, int height, PixelOrder order, const Transform& t)
{
    if (pixels == nullptr || width <= 0 || height <= 0)
        return;
    const ColorLut lut(t, order);
    if (!lut.active)
        return;
    const auto rows = [&](int start, int end) {
        for (int y = start; y < end; ++y) {
            std::uint8_t* px = pixels + static_cast<std::ptrdiff_t>(y) * stride;
            for (int x = 0; x < width; ++x, px += 4)
                lut.apply(px);
        }
    };
    if (static_cast<std::int64_t>(width) * height < 100000) {
        rows(0, height);
        return;
    }
    constexpr int kBlock = 16;
    parallelFor((height + kBlock - 1) / kBlock, [&](int block) {
        const int start = block * kBlock;
        rows(start, std::min(start + kBlock, height));
    });
}

}  // namespace editor::core
