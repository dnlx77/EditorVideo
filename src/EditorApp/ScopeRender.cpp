#include "EditorApp/ScopeRender.h"

#include <QtGui/QFont>
#include <QtGui/QPainter>

#include <algorithm>
#include <cmath>
#include <vector>

namespace editor::app {

using namespace editor::core;

namespace {

// Quanto è luminoso un punto: `fraction` (0..1) è la parte dei pixel che cadono lì. Anche pochi pixel si vedono.
double brightness(double fraction)
{
    if (fraction <= 0.0)
        return 0.0;
    return std::min(1.0, 0.2 + 3.5 * std::sqrt(fraction));
}

struct Rgb
{
    int r, g, b;
};

void addPixel(QImage& image, int x, int y, double level, Rgb color)
{
    if (x < 0 || y < 0 || x >= image.width() || y >= image.height() || level <= 0.0)
        return;
    auto* px = reinterpret_cast<QRgb*>(image.scanLine(y)) + x;
    const int r = std::min(255, qRed(*px) + static_cast<int>(color.r * level));
    const int g = std::min(255, qGreen(*px) + static_cast<int>(color.g * level));
    const int b = std::min(255, qBlue(*px) + static_cast<int>(color.b * level));
    *px = qRgb(r, g, b);
}

const QColor kGrid(255, 255, 255, 55);

// Forma d'onda (o un terzo della parade): colonne dell'immagine in orizzontale nel rettangolo [x0, x0 + w), livelli in verticale.
void drawWaveform(QImage& image, const std::vector<std::uint32_t>& counts, int columns, int rows, int x0, int w, int h, Rgb color)
{
    if (counts.empty() || columns <= 0 || rows <= 0 || w <= 0 || h <= 0)
        return;
    std::vector<float> acc(static_cast<std::size_t>(w) * h, 0.0f);
    const double perPixel = std::max(1.0, static_cast<double>(columns) / w);  // quante colonne cadono su un pixel
    for (int c = 0; c < columns; ++c) {
        const int px = std::min(w - 1, static_cast<int>(static_cast<long long>(c) * w / columns));
        for (int level = 0; level < kScopeLevels; ++level) {
            const std::uint32_t n = counts[static_cast<std::size_t>(c) * kScopeLevels + level];
            if (n == 0)
                continue;
            const int py = h - 1 - static_cast<int>(std::lround(level * (h - 1) / 255.0));
            acc[static_cast<std::size_t>(py) * w + px] += static_cast<float>(n / (static_cast<double>(rows) * perPixel));
        }
    }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            addPixel(image, x0 + x, y, brightness(acc[static_cast<std::size_t>(y) * w + x]), color);
}

void drawLevelGrid(QPainter& p, int x0, int w, int h)
{
    p.setPen(kGrid);
    for (int i = 0; i <= 4; ++i) {
        const int y = h - 1 - static_cast<int>(std::lround(i * (h - 1) / 4.0));
        p.drawLine(x0, y, x0 + w - 1, y);
    }
}

void drawHistogram(QImage& image, const ScopeData& data)
{
    const int w = image.width(), h = image.height();
    const std::uint32_t top = data.maxHistogram();
    if (top == 0)
        return;
    static const Rgb colors[3] = {{210, 40, 40}, {40, 210, 40}, {50, 90, 235}};
    // Il rosso, il verde e il blu si sommano: dove coincidono viene il bianco.
    for (int x = 0; x < w; ++x) {
        const int level = w > 1 ? x * 255 / (w - 1) : 0;
        for (int c = 0; c < 3; ++c) {
            const double value = std::sqrt(static_cast<double>(data.histogram[static_cast<std::size_t>(c)][static_cast<std::size_t>(level)]) / top);
            const int barHeight = static_cast<int>(std::lround(value * (h - 2)));
            for (int y = h - barHeight; y < h; ++y)
                addPixel(image, x, y, 1.0, colors[c]);
        }
    }
}

void drawVectorscopePoints(QImage& image, const ScopeData& data)
{
    const int side = std::min(image.width(), image.height());
    const int ox = (image.width() - side) / 2;
    const int oy = (image.height() - side) / 2;
    if (side < 8)
        return;
    const double scale = (side - 1) / 255.0;
    const std::uint32_t top = data.maxVectorscope();
    if (top > 0) {
        std::vector<float> acc(static_cast<std::size_t>(side) * side, 0.0f);
        for (int cr = 0; cr < kVectorscopeSize; ++cr)
            for (int cb = 0; cb < kVectorscopeSize; ++cb) {
                const std::uint32_t n = data.vectorscope[static_cast<std::size_t>(cr) * kVectorscopeSize + cb];
                if (n == 0)
                    continue;
                const int x = static_cast<int>(std::lround(cb * scale));
                const int y = side - 1 - static_cast<int>(std::lround(cr * scale));  // Cr verso l'alto
                acc[static_cast<std::size_t>(y) * side + x] += static_cast<float>(std::log1p(static_cast<double>(n)) / std::log1p(static_cast<double>(top)));
            }
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {
                const float v = acc[static_cast<std::size_t>(y) * side + x];
                if (v <= 0.0f)
                    continue;
                // (scala logaritmica: anche i colori rari si vedono; ogni punto è 2x2 pixel)
                const double level = std::min(1.0, 0.4 + 0.6 * static_cast<double>(v));
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx)
                        addPixel(image, ox + x + dx, oy + y + dy, level, {120, 255, 150});
            }
    }

}

// La griglia (sopra i punti): cerchio, assi, bersagli al 75% e linea della pelle.
void drawVectorscopeGrid(const QImage& image, const ScopeData& data, QPainter& p)
{
    const int side = std::min(image.width(), image.height());
    const int ox = (image.width() - side) / 2;
    const int oy = (image.height() - side) / 2;
    if (side < 8)
        return;
    const double scale = (side - 1) / 255.0;
    const QPointF c(ox + (side - 1) / 2.0, oy + (side - 1) / 2.0);
    const double radius = (side - 1) / 2.0;
    p.setPen(kGrid);
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(c, radius, radius);
    p.drawLine(QPointF(c.x() - radius, c.y()), QPointF(c.x() + radius, c.y()));
    p.drawLine(QPointF(c.x(), c.y() - radius), QPointF(c.x(), c.y() + radius));
    const double angle = kSkinToneAngleDegrees * 3.14159265358979323846 / 180.0;
    p.setPen(QPen(QColor(240, 200, 130, 200), 1.0));
    p.drawLine(c, QPointF(c.x() + std::cos(angle) * radius, c.y() - std::sin(angle) * radius));
    struct Target
    {
        const char* name;
        int r, g, b;
    };
    static const Target targets[6] = {{"R", 191, 0, 0}, {"Mg", 191, 0, 191}, {"B", 0, 0, 191}, {"Cy", 0, 191, 191}, {"G", 0, 191, 0}, {"Yl", 191, 191, 0}};
    QFont font = p.font();
    font.setPointSizeF(6.5);
    p.setFont(font);
    for (const Target& t : targets) {
        const VectorscopePoint v = vectorscopePoint(t.r, t.g, t.b, data.bt709);
        // (bin = c * 255 + 128: lo stesso passaggio dei conteggi, così i bersagli stanno dove cadono i colori)
        const double bx = std::clamp(v.cb * 255.0 + 128.0, 0.0, 255.0) * scale;
        const double by = side - 1 - std::clamp(v.cr * 255.0 + 128.0, 0.0, 255.0) * scale;
        const QPointF at(ox + bx, oy + by);
        p.setPen(QColor(255, 255, 255, 110));
        p.drawRect(QRectF(at.x() - 4, at.y() - 4, 8, 8));
        p.drawText(QPointF(at.x() + 6, at.y() - 4), QString::fromLatin1(t.name));
    }
}

}  // namespace

QString scopeKindName(ScopeKind kind)
{
    switch (kind) {
    case ScopeKind::Waveform:
        return QStringLiteral("Forma d'onda");
    case ScopeKind::Parade:
        return QStringLiteral("Parade RGB");
    case ScopeKind::Vectorscope:
        return QStringLiteral("Vettorscopio");
    case ScopeKind::Histogram:
        return QStringLiteral("Istogramma");
    }
    return {};
}

QImage renderScope(const ScopeData& data, ScopeKind kind, QSize size)
{
    QImage image(size.expandedTo(QSize(1, 1)), QImage::Format_RGB32);
    image.fill(Qt::black);
    const int w = image.width(), h = image.height();
    const bool has = data.width > 0;
    switch (kind) {
    case ScopeKind::Waveform:
        if (has)
            drawWaveform(image, data.waveform, data.width, data.height, 0, w, h, {120, 255, 150});
        break;
    case ScopeKind::Parade:
        if (has) {
            static const Rgb colors[3] = {{255, 90, 90}, {90, 255, 90}, {110, 140, 255}};
            for (int i = 0; i < 3; ++i) {
                const int x0 = w * i / 3;
                drawWaveform(image, data.parade[static_cast<std::size_t>(i)], data.width, data.height, x0, w * (i + 1) / 3 - x0, h, colors[i]);
            }
        }
        break;
    case ScopeKind::Histogram:
        if (has)
            drawHistogram(image, data);
        break;
    case ScopeKind::Vectorscope:
        break;
    }
    if (kind == ScopeKind::Vectorscope && has)
        drawVectorscopePoints(image, data);
    QPainter p(&image);
    if (kind == ScopeKind::Vectorscope) {
        p.setRenderHint(QPainter::Antialiasing, true);
        drawVectorscopeGrid(image, data, p);
        return image;
    }
    if (kind == ScopeKind::Parade) {
        for (int i = 0; i < 3; ++i) {
            const int x0 = w * i / 3;
            drawLevelGrid(p, x0, w * (i + 1) / 3 - x0, h);
        }
    } else if (kind == ScopeKind::Waveform) {
        drawLevelGrid(p, 0, w, h);
    } else {
        p.setPen(kGrid);
        for (int i = 1; i <= 3; ++i) {
            const int x = static_cast<int>(std::lround(i * (w - 1) / 4.0));
            p.drawLine(x, 0, x, h - 1);
        }
    }
    return image;
}

}  // namespace editor::app
