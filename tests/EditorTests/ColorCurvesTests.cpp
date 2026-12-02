#include "EditorCore/ColorCurves.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

using namespace editor::core;

TEST(ColorCurves, EmptyCurveIsTheDiagonal)
{
    EXPECT_TRUE(ColorCurves{}.neutral());
    for (const double x : {0.0, 0.25, 0.5, 1.0})
        EXPECT_DOUBLE_EQ(evaluateCurve({}, x), x);
    EXPECT_DOUBLE_EQ(evaluateCurve({}, 7.0), 1.0);  // fuori dai limiti: limitato
}

TEST(ColorCurves, PassesThroughItsPointsAndStaysFlatOutside)
{
    const Curve curve = {{0.2, 0.1}, {0.5, 0.7}, {0.9, 0.8}};
    for (const CurvePoint& p : curve)
        EXPECT_NEAR(evaluateCurve(curve, p.x), p.y, 1e-12);
    EXPECT_DOUBLE_EQ(evaluateCurve(curve, 0.0), 0.1);  // prima del primo punto: piatta
    EXPECT_DOUBLE_EQ(evaluateCurve(curve, 1.0), 0.8);  // dopo l'ultimo: piatta
    // Con due soli punti è una retta.
    const Curve line = {{0.0, 0.2}, {1.0, 0.8}};
    EXPECT_NEAR(evaluateCurve(line, 0.5), 0.5, 1e-12);
    EXPECT_NEAR(evaluateCurve(line, 0.25), 0.35, 1e-12);
}

TEST(ColorCurves, SplineNeverOvershootsAndStaysMonotone)
{
    // Un salto brusco fra punti vicini: una spline normale rimbalzerebbe, questa no.
    const Curve curve = {{0.0, 0.0}, {0.4, 0.05}, {0.5, 0.95}, {1.0, 1.0}};
    double previous = -1.0;
    for (int i = 0; i <= 1000; ++i) {
        const double y = evaluateCurve(curve, i / 1000.0);
        EXPECT_GE(y, 0.0);
        EXPECT_LE(y, 1.0);
        EXPECT_GE(y, previous - 1e-12);  // dati crescenti: la curva non scende mai
        previous = y;
    }
    // Dati non monotoni (un punto fuori): resta dentro i valori dei punti.
    const Curve bump = {{0.0, 0.0}, {0.5, 0.9}, {1.0, 0.3}};
    for (int i = 0; i <= 1000; ++i)
        EXPECT_LE(evaluateCurve(bump, i / 1000.0), 0.9 + 1e-12);
}

TEST(ColorCurves, NormalizationSortsClampsMergesAndDropsTheIdentity)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const Curve messy = {{0.8, 0.2}, {-1.0, 2.0}, {nan, 0.5}, {0.5, nan}, {0.4, 0.4}, {0.4001, 0.9}, {1.5, 0.3}};
    const Curve n = normalizedCurve(messy);
    ASSERT_EQ(n.size(), 4u);  // i non numeri e il punto troppo vicino al 0.4 spariscono
    EXPECT_DOUBLE_EQ(n[0].x, 0.0);
    EXPECT_DOUBLE_EQ(n[0].y, 1.0);  // y limitata
    EXPECT_DOUBLE_EQ(n[1].x, 0.4);
    EXPECT_DOUBLE_EQ(n[1].y, 0.4);  // resta il primo dei due vicini
    EXPECT_DOUBLE_EQ(n[2].x, 0.8);
    EXPECT_DOUBLE_EQ(n[3].x, 1.0);
    // La diagonale con i due estremi è «nessuna correzione».
    EXPECT_TRUE(normalizedCurve({{0.0, 0.0}, {1.0, 1.0}}).empty());
    EXPECT_FALSE(normalizedCurve({{0.0, 0.0}, {0.5, 0.5}, {1.0, 1.0}}).empty());
    EXPECT_FALSE(normalizedCurve({{0.0, 0.1}, {1.0, 1.0}}).empty());
    // Al massimo sedici punti.
    Curve many;
    for (int i = 0; i < 40; ++i)
        many.push_back({i / 40.0, 0.5});
    EXPECT_EQ(normalizedCurve(many).size(), kMaxCurvePoints);
    ColorCurves curves;
    curves.of(CurveChannel::Red) = {{0.0, 0.0}, {1.0, 1.0}};
    EXPECT_TRUE(normalizedCurves(curves).neutral());
}

TEST(ColorCurves, TablesApplyChannelThenMaster)
{
    ColorCurves curves;
    curves.of(CurveChannel::Master) = {{0.0, 0.0}, {1.0, 0.5}};  // dimezza tutto
    curves.of(CurveChannel::Green) = {{0.0, 0.2}, {1.0, 1.0}};   // il verde parte da 0.2
    const CurveTables t = curveTables(curves);
    EXPECT_NEAR(t[0][255], 0.5, 1e-6);   // rosso: solo master
    EXPECT_NEAR(t[0][0], 0.0, 1e-6);
    EXPECT_NEAR(t[1][0], 0.1, 1e-6);     // verde: prima 0.2, poi master -> 0.1
    EXPECT_NEAR(t[1][255], 0.5, 1e-6);
    EXPECT_NEAR(t[2][128], 128 / 255.0 * 0.5, 1e-6);
    EXPECT_STREQ(curveChannelName(CurveChannel::Green), "Verde");
}
