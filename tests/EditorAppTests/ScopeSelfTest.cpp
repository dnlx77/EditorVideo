#include "EditorApp/PropertiesPanel.h"
#include "EditorApp/ScopePanel.h"
#include "EditorApp/ScopeRender.h"
#include "SelfTests.h"

#include <QtCore/QStringList>
#include <QtGui/QImage>

#include <cstdio>
#include <memory>
#include <optional>

namespace editor::app {

namespace core = editor::core;

namespace {

// Un fotogramma BGRA generato: rampa di grigi in orizzontale (sinistra nero, destra bianco) con un riquadro blu al centro.
std::shared_ptr<core::VideoFrame> rampFrame(int w, int h, bool bluePatch)
{
    auto frame = std::make_shared<core::VideoFrame>();
    frame->width = w;
    frame->height = h;
    frame->stride = w * 4;
    frame->pixels.resize(static_cast<std::size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            std::uint8_t* p = &frame->pixels[(static_cast<std::size_t>(y) * w + x) * 4];
            const auto v = static_cast<std::uint8_t>(x * 255 / (w - 1));
            p[0] = p[1] = p[2] = v;
            p[3] = 255;
            if (bluePatch && x > w / 3 && x < 2 * w / 3 && y > h / 3 && y < 2 * h / 3) {
                p[0] = 220;  // blu
                p[1] = 40;
                p[2] = 20;
            }
        }
    return frame;
}

bool lit(const QImage& image, int x, int y)
{
    const QRgb c = image.pixel(x, y);
    return qRed(c) + qGreen(c) + qBlue(c) > 120;
}

}  // namespace

// --scope-test: gli scope del colore (ScopePanel e il disegno in ScopeRender) su fotogrammi generati, senza file.
int runScopeTest(const QStringList& /*args*/, qsizetype /*at*/)
{
    SelfCheck check;
    std::printf("Prova degli scope del colore\n");

    PropertiesPanel properties;
    check(properties.scopes() != nullptr, "il pannello Proprietà ha gli scope");

    ScopePanel panel(nullptr, false);  // (senza ricordare la scelta nelle impostazioni)
    panel.setGpu(false);               // di partenza si misura in CPU: la GPU si prova a parte, più sotto
    panel.resize(300, 330);
    check(panel.kind(0) == core::ScopeKind::Histogram && panel.kind(1) == core::ScopeKind::Vectorscope,
          "di partenza: istogramma sopra e vettorscopio sotto");

    std::shared_ptr<core::VideoFrame> frame = rampFrame(960, 540, false);
    core::Transform transform;
    bool present = true;
    panel.source = [&]() -> std::optional<ScopePanel::Source> {
        if (!present)
            return std::nullopt;
        return ScopePanel::Source{frame, transform};
    };
    panel.show();
    panel.refresh(true);
    check(panel.data().width == 480 && panel.data().height == 270, "il fotogramma è ridotto a 480 px di larghezza");

    // Rampa di grigi: nessun colore sul vettorscopio (tutto nel centro) e istogramma di R, G e B uguali.
    const std::size_t center = 128u * core::kVectorscopeSize + 128u;
    check(panel.data().vectorscope[center] == static_cast<std::uint32_t>(480 * 270), "grigi: tutto il vettorscopio sta al centro");
    check(panel.data().histogram[0] == panel.data().histogram[1] && panel.data().histogram[1] == panel.data().histogram[2],
          "grigi: istogrammi di rosso, verde e blu uguali");

    // Non si rimisura se non cambia niente; si rimisura se cambia il fotogramma o la correzione.
    const int before = panel.measureCount();
    panel.refresh();
    check(panel.measureCount() == before, "senza cambiamenti non si rimisura");
    frame = rampFrame(960, 540, true);
    panel.refresh();
    check(panel.measureCount() == before + 1 && panel.data().vectorscope[center] < static_cast<std::uint32_t>(480 * 270),
          "fotogramma nuovo: si rimisura (il riquadro blu esce dal centro)");
    transform.saturation = -1.0;  // bianco e nero: la correzione si misura (gli scope vedono il pezzo corretto)
    panel.refresh();
    check(panel.measureCount() == before + 2 && panel.data().vectorscope[center] == static_cast<std::uint32_t>(480 * 270),
          "con saturazione -100% torna tutto al centro (misura dopo la correzione)");
    transform = core::Transform{};

    // Il disegno: la forma d'onda di una rampa sale in diagonale (basso a sinistra, alto a destra).
    panel.setKinds(core::ScopeKind::Waveform, core::ScopeKind::Parade);
    frame = rampFrame(960, 540, false);
    panel.refresh();
    const QImage wave = panel.rendered(0);
    check(!wave.isNull() && wave.height() > 50, "la forma d'onda è disegnata");
    if (!wave.isNull() && wave.height() > 50) {
        const int w = wave.width(), h = wave.height();
        check(lit(wave, w / 2, h / 2), "forma d'onda: il grigio medio sta a metà altezza");
        check(!lit(wave, 4, 4) && !lit(wave, w - 5, h - 5), "forma d'onda: alto a sinistra e basso a destra restano neri");
    }
    check(panel.kind(0) == core::ScopeKind::Waveform && panel.kind(1) == core::ScopeKind::Parade, "la scelta degli scope si cambia");

    // Il vettorscopio: un riquadro blu cade a destra del centro (Cb positivo) e sotto (Cr negativo); la linea della pelle c'è.
    frame = rampFrame(960, 540, true);
    panel.setKinds(core::ScopeKind::Vectorscope, core::ScopeKind::Histogram);
    panel.refresh();
    const QImage vec = panel.rendered(0);
    int dotX = 0, dotY = 0, count = 0;  // (somma delle posizioni dei punti: serve solo a sapere dove stanno)
    for (int y = 0; y < vec.height(); ++y)
        for (int x = 0; x < vec.width(); ++x) {
            const QRgb c = vec.pixel(x, y);
            if (qGreen(c) > 200 && qRed(c) > 90) {  // i punti dello scope sono verdi chiari; la griglia è grigia o arancione
                dotX += x;
                dotY += y;
                ++count;
            }
        }
    const double cx = vec.width() / 2.0;
    check(count > 0 && dotX / double(count) > cx - 3.0, "vettorscopio: i punti sono disegnati e il blu sta a destra del centro");
    const QImage hist = panel.rendered(1);
    check(lit(hist, hist.width() / 2, hist.height() - 2), "istogramma: la base è disegnata");

    // GPU: con la GPU spenta si misura in CPU; accesa (anche il rasterizzatore software, in CI) i conteggi di rosso, verde e blu sono
    // gli stessi. Senza nessun dispositivo D3D11 (o fuori da Windows) si resta in CPU e la prova si salta.
    frame = rampFrame(960, 540, true);
    panel.refresh();
    check(!panel.usingGpu(), "con la GPU spenta si misura in CPU");
    const core::ScopeData cpuData = panel.data();
    panel.setGpu(true, true);
    panel.refresh();
    if (panel.usingGpu()) {
        check(panel.data().width == cpuData.width && panel.data().height == cpuData.height, "GPU: stessa misura dell'immagine ridotta");
        check(panel.data().histogram[0] == cpuData.histogram[0] && panel.data().histogram[1] == cpuData.histogram[1] &&
                  panel.data().histogram[2] == cpuData.histogram[2],
              "GPU: istogramma di rosso, verde e blu come in CPU");
        check(panel.data().vectorscope.size() == cpuData.vectorscope.size(), "GPU: c'è anche il vettorscopio");
    } else {
        std::printf("  (nessuna GPU utilizzabile qui: prova della GPU saltata)\n");
    }
    panel.setGpu(false);

    // Senza pezzo da misurare gli scope si svuotano.
    present = false;
    panel.refresh();
    check(panel.data().width == 0, "senza pezzo gli scope sono vuoti");

    if (check.failures() == 0)
        std::printf("Tutto giusto.\n");
    return check.failures() == 0 ? 0 : 3;
}

}  // namespace editor::app
