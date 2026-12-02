#include "EditorCore/ColorPresets.h"

namespace editor::core {

void resetColor(Transform& t)
{
    t.exposure = t.contrast = t.saturation = t.temperature = t.tint = 0.0;
    t.shadows = t.highlights = 0.0;
    t.lift = t.gamma = t.gain = ColorWheel{};
    t.lutFile.clear();
    t.lutIntensity = 1.0;
    t.curves = ColorCurves{};
}

const std::vector<ColorPreset>& colorPresets()
{
    static const std::vector<ColorPreset> presets = [] {
        std::vector<ColorPreset> list;
        const auto add = [&](const char* name, auto&& set) {
            ColorPreset p;
            p.name = name;
            set(p.values);
            list.push_back(std::move(p));
        };
        // Ombre verso il verde-azzurro, luci verso l'arancio, un po' di contrasto: il look dei film.
        add("Cinematografico", [](Transform& t) {
            t.contrast = 0.2;
            t.saturation = -0.1;
            t.shadows = 0.1;
            t.highlights = -0.1;
            t.lift = {-0.6, 0.0, 0.0};
            t.gain = {0.5, 0.25, 0.0};
        });
        add("Caldo", [](Transform& t) {
            t.temperature = 0.3;
            t.tint = 0.05;
            t.saturation = 0.1;
        });
        add("Freddo", [](Transform& t) {
            t.temperature = -0.3;
            t.contrast = 0.05;
            t.saturation = -0.05;
        });
        add("Vivace", [](Transform& t) {
            t.saturation = 0.35;
            t.contrast = 0.15;
        });
        add("Bianco e nero", [](Transform& t) {
            t.saturation = -1.0;
            t.contrast = 0.25;
        });
        // Neri alzati e bianchi abbassati, colori spenti.
        add("Sbiadito", [](Transform& t) {
            t.contrast = -0.15;
            t.saturation = -0.25;
            t.curves.of(CurveChannel::Master) = {{0.0, 0.1}, {1.0, 0.93}};
        });
        add("Drammatico", [](Transform& t) {
            t.exposure = -0.15;
            t.contrast = 0.35;
            t.saturation = -0.2;
            t.shadows = -0.2;
            t.highlights = 0.1;
        });
        add("Giorno luminoso", [](Transform& t) {
            t.exposure = 0.2;
            t.contrast = 0.1;
            t.saturation = 0.15;
            t.shadows = 0.15;
        });
        return list;
    }();
    return presets;
}

void applyColorPreset(Transform& t, std::size_t index)
{
    const std::vector<ColorPreset>& presets = colorPresets();
    if (index >= presets.size())
        return;
    resetColor(t);
    const Transform& v = presets[index].values;
    t.exposure = v.exposure;
    t.contrast = v.contrast;
    t.saturation = v.saturation;
    t.temperature = v.temperature;
    t.tint = v.tint;
    t.shadows = v.shadows;
    t.highlights = v.highlights;
    t.lift = v.lift;
    t.gamma = v.gamma;
    t.gain = v.gain;
    t.lutFile = v.lutFile;
    t.lutIntensity = v.lutIntensity;
    t.curves = v.curves;
}

}  // namespace editor::core
