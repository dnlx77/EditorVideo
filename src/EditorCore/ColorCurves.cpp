#include "EditorCore/ColorCurves.h"

#include <algorithm>
#include <cmath>

namespace editor::core {

bool ColorCurves::neutral() const
{
    return std::all_of(curve.begin(), curve.end(), [](const Curve& c) { return c.empty(); });
}

Curve normalizedCurve(Curve curve)
{
    curve.erase(std::remove_if(curve.begin(), curve.end(), [](const CurvePoint& p) { return !std::isfinite(p.x) || !std::isfinite(p.y); }),
                curve.end());
    for (CurvePoint& p : curve) {
        p.x = std::clamp(p.x, 0.0, 1.0);
        p.y = std::clamp(p.y, 0.0, 1.0);
    }
    std::stable_sort(curve.begin(), curve.end(), [](const CurvePoint& a, const CurvePoint& b) { return a.x < b.x; });
    Curve result;
    for (const CurvePoint& p : curve) {
        if (!result.empty() && p.x - result.back().x < kMinCurveGap)
            continue;
        result.push_back(p);
    }
    if (result.size() > kMaxCurvePoints)
        result.resize(kMaxCurvePoints);
    if (result.size() == 2 && result[0].x == 0.0 && result[0].y == 0.0 && result[1].x == 1.0 && result[1].y == 1.0)
        result.clear();
    return result;
}

ColorCurves normalizedCurves(ColorCurves curves)
{
    for (Curve& c : curves.curve)
        c = normalizedCurve(std::move(c));
    return curves;
}

double evaluateCurve(const Curve& curve, double x)
{
    x = std::clamp(std::isfinite(x) ? x : 0.0, 0.0, 1.0);
    if (curve.empty())
        return x;
    const std::size_t n = curve.size();
    if (n == 1 || x <= curve.front().x)
        return std::clamp(curve.front().y, 0.0, 1.0);
    if (x >= curve.back().x)
        return std::clamp(curve.back().y, 0.0, 1.0);
    // Il tratto [i, i+1] che contiene x.
    std::size_t i = 0;
    while (i + 2 < n && curve[i + 1].x <= x)
        ++i;
    // Pendenze dei tratti e tangenti ai punti (spline monotona di Fritsch-Carlson: non esce dai valori dei punti).
    const auto secant = [&](std::size_t k) { return (curve[k + 1].y - curve[k].y) / (curve[k + 1].x - curve[k].x); };
    const auto tangent = [&](std::size_t k) {
        if (k == 0)
            return secant(0);
        if (k == n - 1)
            return secant(n - 2);
        const double a = secant(k - 1);
        const double b = secant(k);
        if (a * b <= 0.0)
            return 0.0;
        return (a + b) / 2.0;
    };
    double m0 = tangent(i);
    double m1 = tangent(i + 1);
    const double d = secant(i);
    if (d == 0.0) {
        m0 = m1 = 0.0;
    } else {
        const double alpha = m0 / d;
        const double beta = m1 / d;
        const double s = alpha * alpha + beta * beta;
        if (s > 9.0) {
            const double tau = 3.0 / std::sqrt(s);
            m0 = tau * alpha * d;
            m1 = tau * beta * d;
        }
    }
    const double h = curve[i + 1].x - curve[i].x;
    const double t = (x - curve[i].x) / h;
    const double t2 = t * t;
    const double t3 = t2 * t;
    const double y = (2 * t3 - 3 * t2 + 1) * curve[i].y + (t3 - 2 * t2 + t) * h * m0 + (-2 * t3 + 3 * t2) * curve[i + 1].y + (t3 - t2) * h * m1;
    return std::clamp(y, 0.0, 1.0);
}

CurveTables curveTables(const ColorCurves& curves)
{
    CurveTables tables;
    const Curve& master = curves.of(CurveChannel::Master);
    const CurveChannel channels[3] = {CurveChannel::Red, CurveChannel::Green, CurveChannel::Blue};
    for (int c = 0; c < 3; ++c)
        for (int v = 0; v < 256; ++v)
            tables[static_cast<std::size_t>(c)][static_cast<std::size_t>(v)] =
                static_cast<float>(evaluateCurve(master, evaluateCurve(curves.of(channels[c]), v / 255.0)));
    return tables;
}

const char* curveChannelName(CurveChannel channel)
{
    switch (channel) {
        case CurveChannel::Master: return "Master";
        case CurveChannel::Red: return "Rosso";
        case CurveChannel::Green: return "Verde";
        case CurveChannel::Blue: return "Blu";
    }
    return "";
}

}  // namespace editor::core
