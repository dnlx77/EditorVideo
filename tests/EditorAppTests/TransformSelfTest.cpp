#include "EditorApp/ColorWheelWidget.h"
#include "EditorApp/CurveEditorWidget.h"
#include "EditorApp/MainWindow.h"
#include "EditorApp/PlayerWidget.h"
#include "EditorApp/PropertiesPanel.h"
#include "SelfTests.h"
#include "EditorApp/TestAccess.h"
#include "EditorApp/TextEditorPanel.h"
#include "EditorCore/VideoDecoder.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QStringList>
#include <QtGui/QImage>
#include <QtGui/QMouseEvent>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDockWidget>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QMenu>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSlider>
#include <QtWidgets/QToolButton>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

namespace editor::app {

namespace core = editor::core;

namespace {

struct Bounds
{
    bool any = false;
    int minX = 0, maxX = 0, minY = 0, maxY = 0;
    int width() const { return any ? maxX - minX + 1 : 0; }
    int height() const { return any ? maxY - minY + 1 : 0; }
    double centerX() const { return (minX + maxX) / 2.0; }
    double centerY() const { return (minY + maxY) / 2.0; }
};

// Il rettangolo dei pixel rossi (R alto, G e B bassi) dell'immagine.
Bounds redBounds(const QImage& image)
{
    Bounds b;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QRgb p = image.pixel(x, y);
            if (qRed(p) < 200 || qGreen(p) > 60 || qBlue(p) > 60)
                continue;
            if (!b.any) {
                b = {true, x, x, y, y};
            } else {
                b.minX = std::min(b.minX, x);
                b.maxX = std::max(b.maxX, x);
                b.minY = std::min(b.minY, y);
                b.maxY = std::max(b.maxY, y);
            }
        }
    }
    return b;
}

std::shared_ptr<core::VideoFrame> redFrame(int width, int height)
{
    auto frame = std::make_shared<core::VideoFrame>();
    frame->width = width;
    frame->height = height;
    frame->stride = width * 4;
    frame->pixels.assign(static_cast<std::size_t>(frame->stride) * height, 0);
    for (std::size_t i = 0; i < frame->pixels.size(); i += 4) {
        frame->pixels[i + 2] = 255;  // rosso (BGRA)
        frame->pixels[i + 3] = 255;
    }
    return frame;
}

template <typename T>
T* child(QWidget& parent, const char* name)
{
    return parent.findChild<T*>(QString::fromLatin1(name));
}

}  // namespace

// --transform-test: vedi SelfTests.h. Codice 0 se tutto è giusto, 3 se un controllo non riesce.
int runTransformTest(const QStringList&, qsizetype)
{
    SelfCheck check;
    std::printf("Prova del pannello Proprietà e delle trasformazioni\n");

    // --- Il pannello da solo.
    {
        PropertiesPanel panel;
        panel.resize(320, 700);
        check(!TestAccess::showingTransform(panel), "all'inizio il pannello mostra un messaggio, non le trasformazioni");
        core::Transform t;
        panel.showTransform(t, 1);
        check(TestAccess::showingTransform(panel), "con un pezzo scelto mostra le trasformazioni");

        core::Transform applied;
        std::string lastField;
        int edits = 0;
        panel.onTransformEdit = [&](const std::function<void(core::Transform&)>& edit, const std::string& field) {
            edit(applied);
            lastField = field;
            ++edits;
        };
        bool fitCalled = false;
        bool fillCalled = false;
        panel.onFit = [&](bool fill) { (fill ? fillCalled : fitCalled) = true; };

        auto* scaleX = child<QDoubleSpinBox>(panel, "scalaX");
        auto* scaleY = child<QDoubleSpinBox>(panel, "scalaY");
        auto* posX = child<QDoubleSpinBox>(panel, "posizioneX");
        auto* rotation = child<QDoubleSpinBox>(panel, "rotazione");
        auto* cropLeft = child<QDoubleSpinBox>(panel, "ritaglioSinistra");
        auto* opacity = child<QDoubleSpinBox>(panel, "opacita");
        check(scaleX && scaleY && posX && rotation && cropLeft && opacity, "tutti i campi ci sono");
        if (!(scaleX && scaleY && posX && rotation && cropLeft && opacity))
            return 3;
        check(std::abs(scaleX->value() - 100.0) < 1e-9 && std::abs(opacity->value() - 100.0) < 1e-9, "i valori di base sono 100%");

        scaleX->setValue(50.0);
        check(edits == 1 && lastField == "scala" && std::abs(applied.scaleX - 0.5) < 1e-9 && std::abs(applied.scaleY - 0.5) < 1e-9,
              "la scala proporzionale cambia larghezza e altezza insieme");
        auto* linked = panel.findChild<QCheckBox*>(QStringLiteral("proporzionale"));
        check(linked != nullptr && linked->isChecked(), "la catenella è chiusa all'inizio");
        if (linked != nullptr)
            linked->setChecked(false);
        scaleY->setValue(25.0);
        check(std::abs(applied.scaleY - 0.25) < 1e-9 && std::abs(applied.scaleX - 0.5) < 1e-9,
              "a catenella aperta cambia solo l'altezza");
        posX->setValue(30.0);
        check(lastField == "posizioneX" && std::abs(applied.posX - 30.0) < 1e-9, "la posizione X arriva in pixel");
        auto* rotationSlider = child<QSlider>(panel, "rotazione_cursore");
        check(rotationSlider != nullptr, "la rotazione ha il cursore");
        if (rotationSlider != nullptr)
            rotationSlider->setValue(45);
        check(std::abs(rotation->value() - 45.0) < 1e-9 && std::abs(applied.rotation - 45.0) < 1e-9,
              "muovere il cursore cambia il campo e la rotazione");
        cropLeft->setValue(25.0);
        check(lastField == "ritaglioSinistra" && std::abs(applied.cropLeft - 0.25) < 1e-9, "il ritaglio è una frazione (25% = 0,25)");
        opacity->setValue(40.0);
        check(std::abs(applied.opacity - 0.4) < 1e-9, "l'opacità è una frazione (40% = 0,4)");
        // Sezione «Colore»: esposizione in stop, gli altri in % (frazioni nella trasformazione), cursori e ripristino.
        auto* exposure = child<QDoubleSpinBox>(panel, "esposizione");
        auto* contrast = child<QDoubleSpinBox>(panel, "contrasto");
        auto* saturation = child<QDoubleSpinBox>(panel, "saturazione");
        auto* temperature = child<QDoubleSpinBox>(panel, "temperatura");
        auto* tint = child<QDoubleSpinBox>(panel, "tinta");
        check(exposure && contrast && saturation && temperature && tint, "i campi del colore ci sono");
        if (exposure && contrast && saturation && temperature && tint) {
            check(exposure->value() == 0.0 && contrast->value() == 0.0 && saturation->value() == 0.0, "il colore parte neutro");
            exposure->setValue(1.25);
            check(lastField == "esposizione" && std::abs(applied.exposure - 1.25) < 1e-9, "l'esposizione arriva in stop");
            contrast->setValue(40.0);
            check(lastField == "contrasto" && std::abs(applied.contrast - 0.4) < 1e-9, "il contrasto è una frazione (40% = 0,4)");
            saturation->setValue(-50.0);
            check(std::abs(applied.saturation + 0.5) < 1e-9, "la saturazione è una frazione (-50% = -0,5)");
            temperature->setValue(30.0);
            tint->setValue(-20.0);
            check(std::abs(applied.temperature - 0.3) < 1e-9 && std::abs(applied.tint + 0.2) < 1e-9, "temperatura e tinta arrivano come frazioni");
            auto* exposureSlider = child<QSlider>(panel, "esposizione_cursore");
            check(exposureSlider != nullptr, "l'esposizione ha il cursore");
            if (exposureSlider != nullptr) {
                exposureSlider->setValue(-20);  // il cursore va a decimi di stop
                check(std::abs(exposure->value() + 2.0) < 1e-9 && std::abs(applied.exposure + 2.0) < 1e-9, "il cursore dell'esposizione va a decimi di stop");
            }
            QToolButton* colorReset = panel.findChild<QToolButton*>(QStringLiteral("coloreRipristina"));
            check(colorReset != nullptr, "c'è il ripristino del colore");
            if (colorReset != nullptr) {
                colorReset->click();
                check(lastField == "colore_ripristina" && !applied.hasColorCorrection() && std::abs(applied.opacity - 0.4) < 1e-9,
                      "il ripristino del colore azzera solo il colore");
            }
            // Il rombo della sezione anima tutto il colore (gruppo «Colore»).
            core::AnimGroup keyGroup = core::AnimGroup::Scale;
            int keyAction = -1;
            panel.onAnimationAction = [&](core::AnimGroup g, PropertiesPanel::AnimAction a) {
                keyGroup = g;
                keyAction = static_cast<int>(a);
            };
            PropertiesPanel::AnimationState keyState;
            keyState.enabled = true;
            panel.showTransform(applied, 1, keyState);
            QToolButton* colorKey = panel.findChild<QToolButton*>(QStringLiteral("chiave%1").arg(static_cast<int>(core::AnimGroup::Color)));
            check(colorKey != nullptr && colorKey->isEnabled(), "la sezione Colore ha il suo rombo");
            if (colorKey != nullptr) {
                colorKey->click();
                check(keyGroup == core::AnimGroup::Color && keyAction == static_cast<int>(PropertiesPanel::AnimAction::ToggleKey),
                      "il rombo del colore mette la chiave sul gruppo Colore");
            }
        }
        // Luci e ombre e le tre ruote (lift, gamma, gain): campi in %, la ruota col mouse e il suo livello, ripristino.
        {
            auto* shadows = child<QDoubleSpinBox>(panel, "ombre");
            auto* highlights = child<QDoubleSpinBox>(panel, "luci");
            auto* liftWheel = static_cast<ColorWheelWidget*>(panel.findChild<QWidget*>(QStringLiteral("lift")));  // (senza moc: niente findChild<ColorWheelWidget*>)
            auto* gainWheel = static_cast<ColorWheelWidget*>(panel.findChild<QWidget*>(QStringLiteral("gain")));  // (senza moc: niente findChild<ColorWheelWidget*>)
            auto* gammaWheel = static_cast<ColorWheelWidget*>(panel.findChild<QWidget*>(QStringLiteral("gamma")));  // (senza moc: niente findChild<ColorWheelWidget*>)
            auto* liftLevel = child<QDoubleSpinBox>(panel, "liftLivello");
            auto* gammaLevel = child<QDoubleSpinBox>(panel, "gammaLivello");
            // Il mouse sulla ruota: pressione, (doppio clic) e rilascio, come i tre eventi veri.
            const auto mouse = [](QWidget* w, QEvent::Type type, const QPointF& pos) {
                QMouseEvent e(type, pos, w->mapToGlobal(pos), Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                              Qt::NoModifier);
                QCoreApplication::sendEvent(w, &e);
            };
            const auto click = [&](QWidget* w, const QPointF& pos) {
                mouse(w, QEvent::MouseButtonPress, pos);
                mouse(w, QEvent::MouseButtonRelease, pos);
            };
            check(shadows && highlights && liftWheel && gainWheel && gammaWheel && liftLevel && gammaLevel, "ci sono luci, ombre e le tre ruote");
            if (shadows && highlights && liftWheel && gainWheel && gammaWheel && liftLevel && gammaLevel) {
                shadows->setValue(35.0);
                highlights->setValue(-20.0);
                check(lastField == "luci" && std::abs(applied.shadows - 0.35) < 1e-9 && std::abs(applied.highlights + 0.2) < 1e-9,
                      "ombre e luci sono frazioni (35% = 0,35)");
                // Un clic sulla ruota a destra del centro mette una tinta verso il rosso; col mouse si arriva al bordo e non oltre.
                click(liftWheel, liftWheel->pointToPosition(0.5, 0.0));
                check(lastField == "lift" && std::abs(applied.lift.x - 0.5) < 0.06 && std::abs(applied.lift.y) < 0.06,
                      "il clic sulla ruota lift mette la tinta (x verso destra)");
                click(gainWheel, QPointF(gainWheel->width() - 1, gainWheel->height() / 2.0));
                check(lastField == "gain" && applied.gain.x > 0.9 && applied.gain.x <= 1.0 + 1e-9, "la ruota gain arriva al bordo e non oltre");
                // Doppio clic: torna al centro.
                mouse(liftWheel, QEvent::MouseButtonPress, liftWheel->pointToPosition(0.3, 0.3));
                mouse(liftWheel, QEvent::MouseButtonDblClick, liftWheel->pointToPosition(0.3, 0.3));
                mouse(liftWheel, QEvent::MouseButtonRelease, liftWheel->pointToPosition(0.3, 0.3));
                check(applied.lift.x == 0.0 && applied.lift.y == 0.0 && liftWheel->pointX() == 0.0, "il doppio clic riporta la ruota al centro");
                liftLevel->setValue(40.0);
                gammaLevel->setValue(-25.0);
                check(lastField == "gammaLivello" && std::abs(applied.lift.level - 0.4) < 1e-9 && std::abs(applied.gamma.level + 0.25) < 1e-9,
                      "il livello di una ruota è una frazione");
                check(applied.hasColorCorrection(), "ruote e luci/ombre contano come correzione colore");
                // Mostrare nuovi valori aggiorna ruote e livelli senza modificare niente.
                core::Transform shown;
                shown.gain.x = 0.4;
                shown.gain.y = -0.2;
                shown.lift.level = -0.6;
                shown.shadows = 0.5;
                const int editsBefore = edits;
                panel.showTransform(shown, 1);
                check(edits == editsBefore && std::abs(gainWheel->pointX() - 0.4) < 1e-9 && std::abs(gainWheel->pointY() + 0.2) < 1e-9
                          && std::abs(liftLevel->value() + 60.0) < 1e-9 && std::abs(shadows->value() - 50.0) < 1e-9,
                      "i campi mostrano ruote e livelli nuovi senza contarli come modifica");
                QToolButton* colorReset2 = panel.findChild<QToolButton*>(QStringLiteral("coloreRipristina"));
                if (colorReset2 != nullptr) {
                    colorReset2->click();
                    check(!applied.hasColorCorrection() && applied.gain.neutral() && applied.shadows == 0.0, "il ripristino del colore azzera anche ruote e ombre");
                }
            }
        }
        // LUT .cube: il pulsante sceglie il file (qui con la scelta finta), l'intensità è una %, la X la toglie, il ripristino la azzera.
        {
            const std::filesystem::path dir = std::filesystem::temp_directory_path() / "editorvideo-lut-panel-test";
            std::filesystem::create_directories(dir);
            const std::string good = (dir / "prova.cube").string();
            {
                std::ofstream out(good, std::ios::binary);
                out << "LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n";
            }
            auto* lutButton = panel.findChild<QPushButton*>(QStringLiteral("lutScegli"));
            auto* lutRemove = panel.findChild<QToolButton*>(QStringLiteral("lutTogli"));
            auto* lutIntensity = child<QDoubleSpinBox>(panel, "lutIntensita");
            check(lutButton && lutRemove && lutIntensity, "ci sono i comandi della LUT");
            if (lutButton && lutRemove && lutIntensity) {
                core::Transform start;
                panel.showTransform(start, 1);
                check(lutButton->text() == QStringLiteral("Scegli…") && !lutRemove->isEnabled() && std::abs(lutIntensity->value() - 100.0) < 1e-9,
                      "senza LUT il pulsante invita a sceglierla e l'intensità è 100%");
                panel.pickLutFile = [&] { return good; };
                lutButton->click();
                check(lastField == "lut" && applied.lutFile == good && std::abs(applied.lutIntensity - 1.0) < 1e-9, "scegliere un file mette la LUT");
                check(applied.hasColorCorrection(), "la LUT conta come correzione colore");
                lutIntensity->setValue(40.0);
                check(lastField == "lutIntensita" && std::abs(applied.lutIntensity - 0.4) < 1e-9, "l'intensità della LUT è una frazione (40% = 0,4)");
                // Mostrando il pezzo con la LUT: il pulsante porta il nome del file e la X si accende.
                core::Transform withLut;
                withLut.lutFile = good;
                withLut.lutIntensity = 0.25;
                panel.showTransform(withLut, 1);
                check(lutButton->text() == QStringLiteral("prova.cube") && lutRemove->isEnabled() && std::abs(lutIntensity->value() - 25.0) < 1e-9,
                      "col pezzo con la LUT il pulsante mostra il nome del file");
                const int editsBefore = edits;
                lutRemove->click();
                check(lastField == "lut" && applied.lutFile.empty() && edits == editsBefore + 1, "la X toglie la LUT");
                // File che manca: il pulsante lo segnala.
                core::Transform missing;
                missing.lutFile = (dir / "manca.cube").string();
                panel.showTransform(missing, 1);
                check(lutButton->text().contains(QStringLiteral("⚠")), "una LUT che non si legge è segnalata sul pulsante");
                // Il ripristino del colore toglie anche la LUT.
                applied.lutFile = good;
                applied.lutIntensity = 0.3;
                panel.showTransform(applied, 1);
                if (auto* reset = panel.findChild<QToolButton*>(QStringLiteral("coloreRipristina")))
                    reset->click();
                check(applied.lutFile.empty() && std::abs(applied.lutIntensity - 1.0) < 1e-9, "il ripristino del colore toglie anche la LUT");
                std::filesystem::remove_all(dir);
            }
        }
        // Curve RGB: il pulsante apre l'editor; col mouse si aggiunge, sposta e toglie un punto; ogni canale ha la sua curva.
        {
            auto* toggle = panel.findChild<QToolButton*>(QStringLiteral("curveMostra"));
            auto* editor = static_cast<CurveEditorWidget*>(panel.findChild<QWidget*>(QStringLiteral("curveEditor")));  // (senza moc)
            auto* redButton = panel.findChild<QToolButton*>(QStringLiteral("curvaRosso"));
            auto* resetButton = panel.findChild<QToolButton*>(QStringLiteral("curvaRipristina"));
            check(toggle && editor && redButton && resetButton, "ci sono i comandi delle curve");
            if (toggle && editor && redButton && resetButton) {
                core::Transform start;
                panel.showTransform(start, 1);
                check(!editor->isVisibleTo(&panel), "l'editor delle curve parte chiuso");
                toggle->click();
                check(editor->isVisibleTo(&panel), "il pulsante apre l'editor delle curve");
                const auto mouse = [&](QEvent::Type type, const QPointF& pos, Qt::MouseButton button, Qt::MouseButtons buttons) {
                    QMouseEvent e(type, pos, editor->mapToGlobal(pos), button, buttons, Qt::NoModifier);
                    QCoreApplication::sendEvent(editor, &e);
                };
                const auto press = [&](double x, double y, Qt::MouseButton b = Qt::LeftButton) {
                    mouse(QEvent::MouseButtonPress, editor->pointToPosition(x, y), b, b);
                };
                const auto move = [&](double x, double y) { mouse(QEvent::MouseMove, editor->pointToPosition(x, y), Qt::NoButton, Qt::LeftButton); };
                const auto release = [&](double x, double y) { mouse(QEvent::MouseButtonRelease, editor->pointToPosition(x, y), Qt::LeftButton, Qt::NoButton); };
                // Un clic nel vuoto aggiunge un punto (sulla diagonale compaiono prima i due estremi).
                press(0.5, 0.8);
                release(0.5, 0.8);
                const core::Curve& master = applied.curves.of(core::CurveChannel::Master);
                check(lastField == "curve" && master.size() == 3 && std::abs(master[1].x - 0.5) < 0.02 && std::abs(master[1].y - 0.8) < 0.02,
                      "un clic nell'editor aggiunge un punto alla curva master");
                check(applied.hasColorCorrection() && applied.curves.of(core::CurveChannel::Red).empty(), "le curve contano come colore, le altre restano vuote");
                // Trascinare il punto lo sposta.
                press(0.5, 0.8);
                move(0.4, 0.3);
                release(0.4, 0.3);
                const core::Curve& moved = applied.curves.of(core::CurveChannel::Master);
                check(moved.size() == 3 && std::abs(moved[1].x - 0.4) < 0.02 && std::abs(moved[1].y - 0.3) < 0.02, "trascinare un punto lo sposta");
                // L'estremo si muove solo in verticale.
                press(0.0, 0.0);
                move(0.3, 0.2);
                release(0.3, 0.2);
                const core::Curve& ends = applied.curves.of(core::CurveChannel::Master);
                check(ends.size() == 3 && ends[0].x == 0.0 && std::abs(ends[0].y - 0.2) < 0.02, "l'estremo sinistro si alza ma non si sposta di lato");
                // Il canale rosso ha la sua curva.
                redButton->click();
                press(0.5, 0.6);
                release(0.5, 0.6);
                check(applied.curves.of(core::CurveChannel::Red).size() == 3 && applied.curves.of(core::CurveChannel::Master).size() == 3,
                      "ogni canale ha la sua curva");
                // Clic destro su un punto lo toglie (ma non un estremo).
                press(0.5, 0.6, Qt::RightButton);
                mouse(QEvent::MouseButtonRelease, editor->pointToPosition(0.5, 0.6), Qt::RightButton, Qt::NoButton);
                check(applied.curves.of(core::CurveChannel::Red).size() == 2, "il clic destro toglie un punto");
                press(1.0, 1.0, Qt::RightButton);
                check(applied.curves.of(core::CurveChannel::Red).size() == 2, "gli estremi non si tolgono");
                // Mostrando un altro pezzo l'editor segue i suoi valori.
                core::Transform other;
                other.curves.of(core::CurveChannel::Blue) = {{0.0, 0.0}, {0.5, 0.7}, {1.0, 1.0}};
                panel.showTransform(other, 1);
                check(editor->curves() == other.curves, "l'editor mostra le curve del pezzo scelto");
                // Il ripristino della curva scelta (rosso) e quello del colore.
                applied = core::Transform{};
                applied.curves = other.curves;
                applied.curves.of(core::CurveChannel::Red) = {{0.0, 0.1}, {1.0, 1.0}};
                panel.showTransform(applied, 1);
                resetButton->click();
                check(applied.curves.of(core::CurveChannel::Red).empty() && !applied.curves.of(core::CurveChannel::Blue).empty(),
                      "il ripristino della curva toglie solo quella scelta");
                if (auto* reset = panel.findChild<QToolButton*>(QStringLiteral("coloreRipristina")))
                    reset->click();
                check(applied.curves.neutral(), "il ripristino del colore toglie anche le curve");
            }
        }
        // Look pronti: il menu sostituisce tutta la correzione colore e lascia il resto.
        {
            auto* presetButton = panel.findChild<QToolButton*>(QStringLiteral("presetColore"));
            check(presetButton != nullptr && presetButton->menu() != nullptr && presetButton->menu()->actions().size() >= 6, "c'è il menu dei look");
            if (presetButton != nullptr && presetButton->menu() != nullptr) {
                QAction* bw = nullptr;
                for (QAction* a : presetButton->menu()->actions()) {
                    if (a->text() == QStringLiteral("Bianco e nero"))
                        bw = a;
                }
                check(bw != nullptr, "il menu ha «Bianco e nero»");
                if (bw != nullptr) {
                    applied = core::Transform{};
                    applied.scaleX = 2.0;
                    applied.exposure = 1.5;
                    applied.lutFile = "C:/lut/prova.cube";
                    bw->trigger();
                    check(lastField == "preset" && std::abs(applied.saturation + 1.0) < 1e-9 && applied.exposure == 0.0 && applied.lutFile.empty()
                              && std::abs(applied.scaleX - 2.0) < 1e-9,
                          "un look sostituisce il colore e lascia la trasformazione");
                }
            }
        }
        QToolButton* flip = nullptr;
        for (QToolButton* b : panel.findChildren<QToolButton*>()) {
            if (b->text().contains(QStringLiteral("↔")))
                flip = b;
        }
        check(flip != nullptr, "c'è il pulsante Specchia in orizzontale");
        if (flip != nullptr)
            flip->click();
        check(applied.flipHorizontal, "Specchia in orizzontale lo accende");
        QPushButton* all = nullptr;
        QPushButton* fit = nullptr;
        QPushButton* fill = nullptr;
        for (QPushButton* b : panel.findChildren<QPushButton*>()) {
            if (b->text() == QStringLiteral("Ripristina tutto"))
                all = b;
            if (b->text() == QStringLiteral("Adatta"))
                fit = b;
            if (b->text() == QStringLiteral("Riempi"))
                fill = b;
        }
        check(all && fit && fill, "ci sono Adatta, Riempi e Ripristina tutto");
        if (all && fit && fill) {
            all->click();
            check(applied.isIdentity() && lastField == "tutto", "Ripristina tutto riporta i valori di base");
            fit->click();
            fill->click();
            check(fitCalled && fillCalled, "Adatta e Riempi arrivano a chi sta in ascolto");
        }

        // Mostrare nuovi valori non è una modifica.
        const int before = edits;
        core::Transform other;
        other.scaleX = other.scaleY = 2.0;
        other.cropTop = 0.1;
        other.rotation = -12.5;
        other.exposure = -0.5;
        other.contrast = 0.25;
        panel.showTransform(other, 3);
        check(edits == before, "mostrare valori nuovi non conta come modifica");
        check(std::abs(scaleX->value() - 200.0) < 1e-9 && std::abs(child<QDoubleSpinBox>(panel, "ritaglioAlto")->value() - 10.0) < 1e-9
                  && std::abs(rotation->value() + 12.5) < 1e-9,
              "i campi mostrano i valori nuovi");
        check(exposure != nullptr && contrast != nullptr && std::abs(exposure->value() + 0.5) < 1e-9 && std::abs(contrast->value() - 25.0) < 1e-9
                  && std::abs(child<QSlider>(panel, "esposizione_cursore")->value() + 5) < 1e-9,
              "i campi del colore mostrano i valori nuovi, anche il cursore");
        panel.showNothing(QStringLiteral("niente"));
        check(!TestAccess::showingTransform(panel), "senza pezzo scelto torna il messaggio");

        // La pagina delle scritte: l'editor sta nel pannello e si alterna con le altre pagine.
        TextEditorPanel textPage;
        panel.setTextPage(&textPage);
        check(!TestAccess::showingText(panel), "la pagina delle scritte non si vede finché non serve");
        core::TextClip clip;
        clip.id = 1;
        clip.text = "Ciao";
        clip.length = 2.0;
        int textEdits = 0;
        textPage.onEdited = [&](const core::TextClip&) { ++textEdits; };
        textPage.setClip(&clip, {});
        panel.showText();
        check(TestAccess::showingText(panel) && !TestAccess::showingTransform(panel) && textPage.isVisibleTo(&panel),
              "con una scritta scelta il pannello mostra il suo editor");
        if (auto* edit = textPage.findChild<QPlainTextEdit*>("testo"))
            edit->setPlainText(QStringLiteral("Altro"));
        check(textEdits > 0, "scrivere nell'editor nel pannello arriva a chi ascolta");
        panel.showTransform(other, 1);
        check(TestAccess::showingTransform(panel) && !TestAccess::showingText(panel), "con un pezzo scelto torna la pagina delle trasformazioni");

        // La pagina delle transizioni: i controlli mostrano i valori e ogni modifica porta tutti i valori a chi ascolta.
        core::TransitionClip transition;
        transition.id = 7;
        transition.type = "dissolvenza";
        transition.duration = 1.5;
        transition.crossfadeAudio = false;
        int transitionEdits = 0;
        std::string transitionField;
        double lastDuration = 0.0;
        bool lastAudio = false;
        panel.onTransitionEdit = [&](const std::string&, const core::TransitionParams&, double duration, bool audio,
                                     const std::string& field) {
            ++transitionEdits;
            transitionField = field;
            lastDuration = duration;
            lastAudio = audio;
        };
        panel.showTransitionClip(transition, 0.1, 3.0);
        auto* durationBox = child<QDoubleSpinBox>(panel, "transizioneDurata");
        auto* audioBox = child<QCheckBox>(panel, "transizioneAudio");
        check(TestAccess::showingTransitionClip(panel) && !TestAccess::showingTransform(panel) && transitionEdits == 0,
              "scegliendo una transizione il pannello mostra la sua pagina (senza contare come modifica)");
        check(std::abs(durationBox->value() - 1.5) < 1e-9 && !audioBox->isChecked() && durationBox->maximum() == 3.0,
              "la pagina mostra durata, audio e limite della transizione");
        durationBox->setValue(2.25);
        check(transitionEdits == 1 && transitionField == "durata" && std::abs(lastDuration - 2.25) < 1e-9 && !lastAudio,
              "cambiare la durata arriva a chi ascolta");
        audioBox->setChecked(true);
        check(transitionEdits == 2 && transitionField == "audio" && lastAudio && std::abs(lastDuration - 2.25) < 1e-9,
              "la dissolvenza incrociata dell'audio arriva a chi ascolta");
        panel.showTransform(other, 1);
        check(TestAccess::showingTransform(panel) && !TestAccess::showingTransitionClip(panel), "da una transizione si torna alle trasformazioni");
    }

    // --- Il fotogramma disegnato con la trasformazione (a pixel).
    {
        PlayerWidget player;
        player.resize(640, 520);
        player.show();
        QCoreApplication::processEvents();
        const QSize project(1280, 720);
        player.showExternalFrame(redFrame(640, 360));
        QCoreApplication::processEvents();
        const Bounds base = redBounds(player.grab().toImage());
        check(base.any && base.width() > 200, "senza trasformazione il fotogramma si vede (rosso)");
        const auto bounds = [&](const core::Transform& t) {
            player.setFrameTransform(t, project);
            QCoreApplication::processEvents();
            return redBounds(player.grab().toImage());
        };
        const auto closeTo = [](double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; };

        core::Transform half;
        half.scaleX = half.scaleY = 0.5;
        const Bounds small = bounds(half);
        check(small.any && closeTo(small.width(), base.width() / 2.0, 5) && closeTo(small.height(), base.height() / 2.0, 5)
                  && closeTo(small.centerX(), base.centerX(), 3) && closeTo(small.centerY(), base.centerY(), 3),
              "scala 50%: metà larghezza e altezza, centrato");

        core::Transform moved = half;
        moved.posX = 320.0;  // un quarto della larghezza del progetto
        const Bounds shifted = bounds(moved);
        check(shifted.any && closeTo(shifted.centerX() - small.centerX(), base.width() / 4.0, 5) && closeTo(shifted.centerY(), small.centerY(), 3),
              "posizione X +320 px: l'immagine va a destra di un quarto del fotogramma");

        core::Transform cropped;
        cropped.cropLeft = 0.5;
        const Bounds cut = bounds(cropped);
        check(cut.any && closeTo(cut.width(), base.width() / 2.0, 5) && closeTo(cut.height(), base.height(), 3)
                  && closeTo(cut.centerX(), base.centerX() + base.width() / 4.0, 4),
              "ritaglio sinistro 50%: resta la metà destra, dove stava");

        core::Transform turned;
        turned.rotation = 90.0;
        const Bounds rot = bounds(turned);
        check(rot.any && closeTo(rot.width(), base.height(), 5) && closeTo(rot.height(), base.height(), 5),
              "rotazione 90°: l'immagine esce dal fotogramma in alto e in basso (ritagliata) ed è larga quanto era alta");

        core::Transform faded;
        faded.opacity = 0.5;
        player.setFrameTransform(faded, project);
        QCoreApplication::processEvents();
        const QImage fadedImage = player.grab().toImage();
        const QRgb center = fadedImage.pixel(static_cast<int>(base.centerX()), static_cast<int>(base.centerY()));
        check(qRed(center) > 110 && qRed(center) < 146 && qGreen(center) < 30, "opacità 50%: rosso a metà sul nero");

        const Bounds again = bounds(core::Transform{});
        check(again.any && again.width() == base.width() && again.height() == base.height() && closeTo(again.centerX(), base.centerX(), 1),
              "tornando ai valori di base il disegno è quello di prima");
    }

    // --- Il pannello nella finestra.
    {
        MainWindow window;
        window.show();
        QCoreApplication::processEvents();
        QDockWidget* dock = TestAccess::propertiesDock(window);
        check(dock != nullptr && TestAccess::propertiesPanel(window) != nullptr && dock->widget() == TestAccess::propertiesPanel(window),
              "la finestra ha il pannello Proprietà");
        check(dock != nullptr && dock->windowTitle() == QStringLiteral("Proprietà") && !dock->isFloating() && dock->isVisible(),
              "è agganciato, visibile e si chiama Proprietà");
        check(dock != nullptr && dock->geometry().left() >= TestAccess::programDock(window)->geometry().right() - 2,
              "sta all'estremo destro, dopo il Montaggio");
        check(TestAccess::propertiesPanel(window) != nullptr && !TestAccess::showingTransform(*TestAccess::propertiesPanel(window)),
              "senza pezzi scelti non mostra le trasformazioni");
        // La scheda «Colore»: accanto a Proprietà, con i controlli del colore (non più nella pagina delle trasformazioni).
        QDockWidget* colorDock = TestAccess::colorDock(window);
        PropertiesPanel* props = TestAccess::propertiesPanel(window);
        check(colorDock != nullptr && props != nullptr && colorDock->widget() == props->colorPage(), "la finestra ha la scheda Colore");
        check(colorDock != nullptr && colorDock->windowTitle() == QStringLiteral("Colore") && !colorDock->isFloating(),
              "la scheda si chiama Colore ed è agganciata");
        check(colorDock != nullptr && dock != nullptr && window.tabifiedDockWidgets(dock).contains(colorDock),
              "la scheda Colore è accanto a Proprietà");
        if (props != nullptr && colorDock != nullptr) {
            auto* exposure = props->findChild<QDoubleSpinBox*>(QStringLiteral("esposizione"));
            check(exposure != nullptr && colorDock->isAncestorOf(exposure),
                  "i controlli del colore stanno nella scheda Colore");
            check(exposure != nullptr && props->findChild<QWidget*>(QStringLiteral("scope")) != nullptr
                      && colorDock->isAncestorOf(props->findChild<QWidget*>(QStringLiteral("scope"))),
                  "gli scope stanno nella scheda Colore");
            check(exposure != nullptr && !exposure->isVisibleTo(props->colorPage()), "senza pezzi scelti la scheda Colore mostra solo un messaggio");
            props->showTransform(core::Transform{}, 1);
            check(exposure != nullptr && exposure->isVisibleTo(props->colorPage()), "con un pezzo scelto la scheda Colore mostra i controlli");
            props->showNothing(QStringLiteral("x"));
            check(exposure != nullptr && !exposure->isVisibleTo(props->colorPage()), "tolta la scelta torna il messaggio");
        }
    }

    std::printf(check.failures() == 0 ? "Tutte le prove sono riuscite.\n" : "Prove non riuscite: %d\n", check.failures());
    return check.failures() == 0 ? 0 : 3;
}

}  // namespace editor::app
