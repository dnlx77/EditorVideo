#include "EditorCore/Transform.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace editor::core {

namespace {

double finiteOr(double value, double fallback)
{
    return std::isfinite(value) ? value : fallback;
}

// Un lato opposto all'altro: si riducono in proporzione se la somma supera il limite.
void limitPair(double& a, double& b)
{
    a = std::clamp(finiteOr(a, 0.0), 0.0, kMaxCrop);
    b = std::clamp(finiteOr(b, 0.0), 0.0, kMaxCrop);
    const double sum = a + b;
    if (sum > kMaxCrop) {
        a *= kMaxCrop / sum;
        b *= kMaxCrop / sum;
    }
}

// Una ruota nei suoi limiti: x e y nel disco di raggio 1, livello in -1..1.
ColorWheel limitWheel(ColorWheel w)
{
    w.x = std::clamp(finiteOr(w.x, 0.0), -1.0, 1.0);
    w.y = std::clamp(finiteOr(w.y, 0.0), -1.0, 1.0);
    const double radius = std::hypot(w.x, w.y);
    if (radius > 1.0) {
        w.x /= radius;
        w.y /= radius;
    }
    w.level = std::clamp(finiteOr(w.level, 0.0), -1.0, 1.0);
    return w;
}

}  // namespace

bool Transform::movesPicture() const
{
    Transform base;
    base.opacity = opacity;
    base.exposure = exposure;
    base.contrast = contrast;
    base.saturation = saturation;
    base.temperature = temperature;
    base.tint = tint;
    base.shadows = shadows;
    base.highlights = highlights;
    base.lift = lift;
    base.gamma = gamma;
    base.gain = gain;
    base.lutFile = lutFile;
    base.lutIntensity = lutIntensity;
    base.curves = curves;
    return !(*this == base);
}

bool Transform::hasColorCorrection() const
{
    return exposure != 0.0 || contrast != 0.0 || saturation != 0.0 || temperature != 0.0 || tint != 0.0 || shadows != 0.0
           || highlights != 0.0 || !lift.neutral() || !gamma.neutral() || !gain.neutral()
           || !lutFile.empty() || !curves.neutral();
}

Transform normalized(Transform t)
{
    t.scaleX = std::clamp(finiteOr(t.scaleX, 1.0), kMinScale, kMaxScale);
    t.scaleY = std::clamp(finiteOr(t.scaleY, 1.0), kMinScale, kMaxScale);
    t.posX = std::clamp(finiteOr(t.posX, 0.0), -kMaxPosition, kMaxPosition);
    t.posY = std::clamp(finiteOr(t.posY, 0.0), -kMaxPosition, kMaxPosition);
    t.rotation = std::clamp(finiteOr(t.rotation, 0.0), -kMaxRotation, kMaxRotation);
    limitPair(t.cropLeft, t.cropRight);
    limitPair(t.cropTop, t.cropBottom);
    t.opacity = std::clamp(finiteOr(t.opacity, 1.0), 0.0, 1.0);
    t.exposure = std::clamp(finiteOr(t.exposure, 0.0), -kMaxExposure, kMaxExposure);
    t.contrast = std::clamp(finiteOr(t.contrast, 0.0), -1.0, 1.0);
    t.saturation = std::clamp(finiteOr(t.saturation, 0.0), -1.0, 1.0);
    t.temperature = std::clamp(finiteOr(t.temperature, 0.0), -1.0, 1.0);
    t.tint = std::clamp(finiteOr(t.tint, 0.0), -1.0, 1.0);
    t.shadows = std::clamp(finiteOr(t.shadows, 0.0), -1.0, 1.0);
    t.highlights = std::clamp(finiteOr(t.highlights, 0.0), -1.0, 1.0);
    t.lift = limitWheel(t.lift);
    t.gamma = limitWheel(t.gamma);
    t.gain = limitWheel(t.gain);
    t.lutIntensity = std::clamp(finiteOr(t.lutIntensity, 1.0), 0.0, 1.0);
    t.curves = normalizedCurves(std::move(t.curves));
    return t;
}

Affine Affine::inverse() const
{
    const double det = a * d - b * c;
    if (std::abs(det) < 1e-12)
        return {};
    Affine r;
    r.a = d / det;
    r.b = -b / det;
    r.c = -c / det;
    r.d = a / det;
    r.tx = -(r.a * tx + r.c * ty);
    r.ty = -(r.b * tx + r.d * ty);
    return r;
}

Affine linearPart(const Transform& t, double extraScale)
{
    const double ex = extraScale * t.scaleX * (t.flipHorizontal ? -1.0 : 1.0);
    const double ey = extraScale * t.scaleY * (t.flipVertical ? -1.0 : 1.0);
    const double radians = t.rotation * std::numbers::pi / 180.0;
    const double cs = std::cos(radians);
    const double sn = std::sin(radians);
    Affine m;
    m.a = cs * ex;
    m.b = sn * ex;
    m.c = -sn * ey;
    m.d = cs * ey;
    return m;
}

PixelBounds pixelBounds(const std::array<Point2, 4>& points, int width, int height)
{
    double minX = points[0].x, maxX = points[0].x, minY = points[0].y, maxY = points[0].y;
    for (const Point2& p : points) {
        minX = std::min(minX, p.x);
        maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y);
        maxY = std::max(maxY, p.y);
    }
    PixelBounds b;
    b.x0 = std::max(0, static_cast<int>(std::floor(minX)) - 1);
    b.y0 = std::max(0, static_cast<int>(std::floor(minY)) - 1);
    b.x1 = std::min(width, static_cast<int>(std::ceil(maxX)) + 1);
    b.y1 = std::min(height, static_cast<int>(std::ceil(maxY)) + 1);
    return b;
}

TransformGeometry computeGeometry(const Transform& transform, int sourceWidth, int sourceHeight, int projectWidth, int projectHeight)
{
    TransformGeometry g;
    if (sourceWidth <= 0 || sourceHeight <= 0 || projectWidth <= 0 || projectHeight <= 0)
        return g;
    const Transform t = normalized(transform);
    const double sw = sourceWidth;
    const double sh = sourceHeight;

    // Adattato al progetto (scala 100%), poi la scala scelta, con lo specchio come scala negativa.
    // p' = centro + R * D * (p - centro del file).
    g.toProject = linearPart(t, std::min(projectWidth / sw, projectHeight / sh));
    const double cx = projectWidth / 2.0 + t.posX;
    const double cy = projectHeight / 2.0 + t.posY;
    g.toProject.tx = cx - (g.toProject.a * sw / 2.0 + g.toProject.c * sh / 2.0);
    g.toProject.ty = cy - (g.toProject.b * sw / 2.0 + g.toProject.d * sh / 2.0);

    // I ritagli sono quelli che si vedono sullo schermo: con lo specchio il lato sinistro dello schermo è quello destro del file.
    g.sourceLeft = (t.flipHorizontal ? t.cropRight : t.cropLeft) * sw;
    g.sourceRight = (1.0 - (t.flipHorizontal ? t.cropLeft : t.cropRight)) * sw;
    g.sourceTop = (t.flipVertical ? t.cropBottom : t.cropTop) * sh;
    g.sourceBottom = (1.0 - (t.flipVertical ? t.cropTop : t.cropBottom)) * sh;
    g.corners = {g.toProject.apply(g.sourceLeft, g.sourceTop), g.toProject.apply(g.sourceRight, g.sourceTop),
                 g.toProject.apply(g.sourceRight, g.sourceBottom), g.toProject.apply(g.sourceLeft, g.sourceBottom)};
    g.fullCorners = {g.toProject.apply(0, 0), g.toProject.apply(sw, 0), g.toProject.apply(sw, sh), g.toProject.apply(0, sh)};
    g.opacity = t.opacity;
    return g;
}

namespace {

// Un numero senza zeri inutili: 150, 12,5 (virgola all'italiana).
std::string number(double value, int decimals)
{
    char text[32];
    std::snprintf(text, sizeof text, "%.*f", decimals, value);
    std::string out = text;
    if (out.find('.') != std::string::npos) {
        while (out.back() == '0')
            out.pop_back();
        if (out.back() == '.')
            out.pop_back();
    }
    const std::size_t dot = out.find('.');
    if (dot != std::string::npos)
        out[dot] = ',';
    return out == "-0" ? "0" : out;
}

}  // namespace

std::vector<std::string> describeTransform(const Transform& input)
{
    const Transform t = normalized(input);
    const Transform base;
    std::vector<std::string> lines;
    if (t.scaleX != base.scaleX || t.scaleY != base.scaleY) {
        if (std::abs(t.scaleX - t.scaleY) < 1e-9)
            lines.push_back("Scala " + number(t.scaleX * 100.0, 1) + "%");
        else
            lines.push_back("Scala " + number(t.scaleX * 100.0, 1) + "% × " + number(t.scaleY * 100.0, 1) + "%");
    }
    if (t.posX != base.posX || t.posY != base.posY)
        lines.push_back("Posizione " + number(t.posX, 1) + ", " + number(t.posY, 1) + " px");
    if (t.rotation != base.rotation)
        lines.push_back("Rotazione " + number(t.rotation, 1) + "°");
    if (t.cropLeft != 0.0 || t.cropRight != 0.0 || t.cropTop != 0.0 || t.cropBottom != 0.0) {
        std::string crop = "Ritaglio";
        const auto side = [&](const char* name, double value) {
            if (value != 0.0)
                crop += std::string(" ") + name + " " + number(value * 100.0, 1) + "%";
        };
        side("sinistra", t.cropLeft);
        side("destra", t.cropRight);
        side("alto", t.cropTop);
        side("basso", t.cropBottom);
        lines.push_back(crop);
    }
    if (t.flipHorizontal)
        lines.push_back("Specchiato in orizzontale");
    if (t.flipVertical)
        lines.push_back("Specchiato in verticale");
    if (t.opacity != base.opacity)
        lines.push_back("Opacità " + number(t.opacity * 100.0, 1) + "%");
    // La correzione colore: stop per l'esposizione, percentuali con segno per gli altri.
    const auto signedNumber = [](double value, int decimals) { return std::string(value > 0.0 ? "+" : "") + number(value, decimals); };
    if (t.exposure != base.exposure)
        lines.push_back("Esposizione " + signedNumber(t.exposure, 2) + " EV");
    if (t.contrast != base.contrast)
        lines.push_back("Contrasto " + signedNumber(t.contrast * 100.0, 0) + "%");
    if (t.saturation != base.saturation)
        lines.push_back("Saturazione " + signedNumber(t.saturation * 100.0, 0) + "%");
    if (t.temperature != base.temperature)
        lines.push_back("Temperatura " + signedNumber(t.temperature * 100.0, 0) + "%");
    if (t.tint != base.tint)
        lines.push_back("Tinta " + signedNumber(t.tint * 100.0, 0) + "%");
    if (t.shadows != base.shadows)
        lines.push_back("Ombre " + signedNumber(t.shadows * 100.0, 0) + "%");
    if (t.highlights != base.highlights)
        lines.push_back("Luci " + signedNumber(t.highlights * 100.0, 0) + "%");
    const auto wheelLine = [&](const char* name, const ColorWheel& w) {
        if (w.neutral())
            return;
        std::string line = std::string(name);
        if (w.level != 0.0)
            line += " " + signedNumber(w.level * 100.0, 0) + "%";
        if (w.x != 0.0 || w.y != 0.0)
            line += " (colore " + number(std::hypot(w.x, w.y) * 100.0, 0) + "%)";
        lines.push_back(line);
    };
    wheelLine("Lift", t.lift);
    wheelLine("Gamma", t.gamma);
    wheelLine("Gain", t.gain);
    if (!t.lutFile.empty()) {
        std::string name = t.lutFile;
        const std::size_t slash = name.find_last_of("/\\");
        if (slash != std::string::npos)
            name = name.substr(slash + 1);
        lines.push_back("LUT " + name + " " + number(t.lutIntensity * 100.0, 0) + "%");
    }
    if (!t.curves.neutral()) {
        std::string line = "Curve";
        const char* separator = " ";
        for (int i = 0; i < kCurveCount; ++i) {
            if (t.curves.curve[static_cast<std::size_t>(i)].empty())
                continue;
            line += separator + std::string(curveChannelName(static_cast<CurveChannel>(i)));
            separator = ", ";
        }
        lines.push_back(line);
    }
    return lines;
}

}  // namespace editor::core
