#include "EditorCore/ScopeData.h"

#include <algorithm>
#include <cmath>

namespace editor::core {

namespace {

struct Matrix
{
    double kr;
    double kb;
};

Matrix matrixOf(bool bt709) { return bt709 ? Matrix{0.2126, 0.0722} : Matrix{0.299, 0.114}; }

// Luminanza arrotondata a un livello 0..255.
int lumaLevel(int r, int g, int b, const Matrix& m)
{
    const double kg = 1.0 - m.kr - m.kb;
    const double y = m.kr * r + kg * g + m.kb * b;
    return std::clamp(static_cast<int>(std::lround(y)), 0, 255);
}

VectorscopePoint chroma(int r, int g, int b, const Matrix& m)
{
    const double kg = 1.0 - m.kr - m.kb;
    const double y = (m.kr * r + kg * g + m.kb * b) / 255.0;
    const double rn = r / 255.0, bn = b / 255.0;
    return {(bn - y) / (2.0 * (1.0 - m.kb)), (rn - y) / (2.0 * (1.0 - m.kr))};
}

// Nessun colore (0) sta sempre nel bin 128; -0.5 e +0.5 stanno ai bordi (0 e 255). Il piccolo margine (1e-4) toglie l'incertezza
// dei valori esattamente a metà (i primari e secondari puri cadono proprio lì): CPU e GPU scelgono così lo stesso bin.
int chromaBin(double c) { return std::clamp(static_cast<int>(std::floor(c * 255.0 + 128.5 + 1e-4)), 0, kVectorscopeSize - 1); }

std::uint32_t maxOf(const std::vector<std::uint32_t>& v) { return v.empty() ? 0u : *std::max_element(v.begin(), v.end()); }

}  // namespace

std::uint32_t ScopeData::maxWaveform() const { return maxOf(waveform); }

std::uint32_t ScopeData::maxParade() const
{
    std::uint32_t best = 0;
    for (const auto& channel : parade)
        best = std::max(best, maxOf(channel));
    return best;
}

std::uint32_t ScopeData::maxVectorscope() const { return maxOf(vectorscope); }

std::uint32_t ScopeData::maxHistogram() const
{
    std::uint32_t best = 0;
    for (const auto& channel : histogram)
        best = std::max(best, *std::max_element(channel.begin(), channel.end()));
    return best;
}

ScopeData computeScopes(const std::uint8_t* pixels, int stride, int width, int height, PixelOrder order, bool bt709)
{
    ScopeData data;
    data.bt709 = bt709;
    if (pixels == nullptr || width <= 0 || height <= 0)
        return data;
    data.width = width;
    data.height = height;
    const Matrix m = matrixOf(bt709);
    const std::size_t columns = static_cast<std::size_t>(width);
    data.waveform.assign(columns * kScopeLevels, 0);
    for (auto& channel : data.parade)
        channel.assign(columns * kScopeLevels, 0);
    data.vectorscope.assign(static_cast<std::size_t>(kVectorscopeSize) * kVectorscopeSize, 0);

    const int rIndex = order == PixelOrder::Bgra ? 2 : 0;
    const int bIndex = order == PixelOrder::Bgra ? 0 : 2;
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* row = pixels + static_cast<std::ptrdiff_t>(y) * stride;
        for (int x = 0; x < width; ++x) {
            const std::uint8_t* px = row + x * 4;
            const int r = px[rIndex], g = px[1], b = px[bIndex];
            const int luma = lumaLevel(r, g, b, m);
            const std::size_t base = static_cast<std::size_t>(x) * kScopeLevels;
            ++data.waveform[base + luma];
            ++data.parade[0][base + r];
            ++data.parade[1][base + g];
            ++data.parade[2][base + b];
            const VectorscopePoint c = chroma(r, g, b, m);
            ++data.vectorscope[static_cast<std::size_t>(chromaBin(c.cr)) * kVectorscopeSize + chromaBin(c.cb)];
            ++data.histogram[0][r];
            ++data.histogram[1][g];
            ++data.histogram[2][b];
            ++data.histogram[3][luma];
        }
    }
    return data;
}

void scopeDownscale(const std::uint8_t* pixels, int stride, int width, int height, int targetWidth, std::vector<std::uint8_t>& out,
                    int& outWidth, int& outHeight)
{
    out.clear();
    outWidth = 0;
    outHeight = 0;
    if (pixels == nullptr || width <= 0 || height <= 0 || targetWidth <= 0)
        return;
    const int w = std::min(width, targetWidth);
    const int h = std::max(1, static_cast<int>(std::lround(static_cast<double>(height) * w / width)));
    outWidth = w;
    outHeight = h;
    out.assign(static_cast<std::size_t>(w) * h * 4, 0);
    for (int y = 0; y < h; ++y) {
        const int y0 = static_cast<int>(static_cast<long long>(y) * height / h);
        const int y1 = std::max(y0 + 1, static_cast<int>(static_cast<long long>(y + 1) * height / h));
        for (int x = 0; x < w; ++x) {
            const int x0 = static_cast<int>(static_cast<long long>(x) * width / w);
            const int x1 = std::max(x0 + 1, static_cast<int>(static_cast<long long>(x + 1) * width / w));
            int sum[4] = {0, 0, 0, 0};
            for (int yy = y0; yy < y1; ++yy) {
                const std::uint8_t* row = pixels + static_cast<std::ptrdiff_t>(yy) * stride;
                for (int xx = x0; xx < x1; ++xx)
                    for (int c = 0; c < 4; ++c)
                        sum[c] += row[xx * 4 + c];
            }
            const int count = (y1 - y0) * (x1 - x0);
            std::uint8_t* dst = &out[(static_cast<std::size_t>(y) * w + x) * 4];
            for (int c = 0; c < 4; ++c)
                dst[c] = static_cast<std::uint8_t>((sum[c] + count / 2) / count);
        }
    }
}

VectorscopePoint vectorscopePoint(int r, int g, int b, bool bt709) { return chroma(r, g, b, matrixOf(bt709)); }

}  // namespace editor::core
