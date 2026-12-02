#include "EditorCore/ColorPresets.h"

#include <gtest/gtest.h>

#include <set>

using namespace editor::core;

TEST(ColorPresets, AllPresetsAreValidAndDistinct)
{
    const std::vector<ColorPreset>& presets = colorPresets();
    ASSERT_GE(presets.size(), 6u);
    std::set<std::string> names;
    for (std::size_t i = 0; i < presets.size(); ++i) {
        EXPECT_TRUE(names.insert(presets[i].name).second) << presets[i].name;  // nomi diversi
        Transform t;
        applyColorPreset(t, i);
        EXPECT_TRUE(t.hasColorCorrection()) << presets[i].name;
        EXPECT_EQ(t, normalized(t)) << presets[i].name;  // tutti i valori sono nei limiti
        EXPECT_FALSE(t.movesPicture()) << presets[i].name;
    }
}

TEST(ColorPresets, ApplyingReplacesTheColorAndKeepsTheRest)
{
    Transform t;
    t.scaleX = 2.0;
    t.rotation = 15.0;
    t.opacity = 0.5;
    t.flipHorizontal = true;
    t.exposure = 1.0;
    t.lutFile = "C:/lut/qualcosa.cube";
    t.curves.of(CurveChannel::Blue) = {{0.0, 0.2}, {1.0, 1.0}};
    t.gain = {0.9, 0.1, 0.5};
    const std::vector<ColorPreset>& presets = colorPresets();
    std::size_t bw = presets.size();
    for (std::size_t i = 0; i < presets.size(); ++i)
        if (presets[i].name == "Bianco e nero")
            bw = i;
    ASSERT_LT(bw, presets.size());
    applyColorPreset(t, bw);
    EXPECT_DOUBLE_EQ(t.saturation, -1.0);
    EXPECT_DOUBLE_EQ(t.exposure, 0.0);   // il colore di prima è sparito
    EXPECT_TRUE(t.lutFile.empty());
    EXPECT_TRUE(t.curves.neutral());
    EXPECT_TRUE(t.gain.neutral());
    EXPECT_DOUBLE_EQ(t.scaleX, 2.0);     // il resto resta
    EXPECT_DOUBLE_EQ(t.rotation, 15.0);
    EXPECT_DOUBLE_EQ(t.opacity, 0.5);
    EXPECT_TRUE(t.flipHorizontal);
    // Un indice che non c'è non cambia niente.
    const Transform before = t;
    applyColorPreset(t, presets.size() + 3);
    EXPECT_EQ(t, before);
}

TEST(ColorPresets, ResetColorClearsEverythingColor)
{
    Transform t;
    applyColorPreset(t, 0);
    t.lutFile = "x.cube";
    t.lutIntensity = 0.3;
    t.scaleY = 3.0;
    resetColor(t);
    EXPECT_FALSE(t.hasColorCorrection());
    EXPECT_DOUBLE_EQ(t.lutIntensity, 1.0);
    EXPECT_DOUBLE_EQ(t.scaleY, 3.0);
}
