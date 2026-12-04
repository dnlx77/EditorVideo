#include "EditorApp/PropertiesPanel.h"
#include "EditorApp/AnimColors.h"
#include "EditorApp/ColorWheelWidget.h"
#include "EditorApp/CurveEditorWidget.h"
#include "EditorApp/ScopePanel.h"
#include "EditorCore/ColorPresets.h"
#include "EditorCore/CubeLut.h"
#include "EditorCore/PathUtil.h"
#include "EditorApp/TextEditorPanel.h"
#include "EditorCore/Speed.h"

#include <QtCore/QSignalBlocker>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSlider>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace editor::app {

namespace {
const QString kColorNeedsClip = QStringLiteral("Scegli un pezzo video o un'immagine sulla linea del tempo per correggerne il colore.");
}

PropertiesPanel::PropertiesPanel(QWidget* parent)
    : QWidget(parent)
{
    stack_ = new QStackedWidget;
    message_ = new QLabel;
    message_->setWordWrap(true);
    message_->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
    message_->setMargin(12);
    stack_->addWidget(message_);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(buildTransformPage());
    stack_->addWidget(scroll);
    transformPage_ = scroll;
    transitionPage_ = buildTransitionPage();
    stack_->addWidget(transitionPage_);
    {
        audioPage_ = new QWidget;
        auto* audioLayout = new QVBoxLayout(audioPage_);
        audioLayout->setContentsMargins(6, 4, 6, 4);
        speedAudio_ = buildSpeedBox();
        audioLayout->addWidget(speedAudio_.box);
        auto* note = new QLabel(QStringLiteral("Per l'audio il livello si cambia con la linea sulla clip e con i comandi della corsia."));
        note->setWordWrap(true);
        audioLayout->addWidget(note);
        audioLayout->addStretch(1);
        stack_->addWidget(audioPage_);
    }
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(stack_);
    setMinimumWidth(230);
    showNothing(QStringLiteral("Scegli un oggetto sulla linea del tempo per vederne e cambiarne le proprietà."));
}

PropertiesPanel::Row PropertiesPanel::addRow(QVBoxLayout* into, const QString& label, double min, double max, double step,
                                             int decimals, const QString& suffix, int sliderMin, int sliderMax,
                                             double sliderScale, const char* name)
{
    Row row;
    row.sliderScale = sliderScale;
    row.spin = new QDoubleSpinBox;
    row.spin->setRange(min, max);
    row.spin->setSingleStep(step);
    row.spin->setDecimals(decimals);
    row.spin->setSuffix(suffix);
    row.spin->setObjectName(QString::fromLatin1(name));
    row.spin->setKeyboardTracking(false);  // si applica con Invio o uscendo dal campo, non a ogni cifra
    // Stile minimale: caselle strette e basse, senza frecce.
    row.spin->setFixedWidth(70);
    row.spin->setFixedHeight(20);
    row.spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    row.spin->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto* line = new QHBoxLayout;
    line->setSpacing(4);
    auto* caption = new QLabel(label);
    caption->setFixedWidth(70);
    line->addWidget(caption);
    line->addWidget(row.spin);
    if (sliderMax > sliderMin) {
        row.slider = new QSlider(Qt::Horizontal);
        row.slider->setRange(sliderMin, sliderMax);
        row.slider->setObjectName(QString::fromLatin1(name) + QStringLiteral("_cursore"));
        line->addWidget(row.slider, 1);
        QDoubleSpinBox* spin = row.spin;
        QSlider* slider = row.slider;
        connect(slider, &QSlider::valueChanged, this, [spin, sliderScale](int v) { spin->setValue(v / sliderScale); });
        connect(spin, &QDoubleSpinBox::valueChanged, this, [slider, sliderScale](double v) {
            const QSignalBlocker block(slider);
            slider->setValue(static_cast<int>(std::lround(v * sliderScale)));
        });
    }
    else
        line->addStretch(1);
    into->addLayout(line);
    return row;
}

void PropertiesPanel::edited(const std::string& field, std::function<void(core::Transform&)> edit)
{
    if (updating_ || !onTransformEdit)
        return;
    onTransformEdit(edit, field);
}

void PropertiesPanel::chooseLut()
{
    if (updating_)
        return;
    std::string path;
    if (pickLutFile) {
        path = pickLutFile();
    } else {
        const QString start = shown_.lutFile.empty() ? QString() : QString::fromStdString(core::utf8FromPath(core::pathFromUtf8(shown_.lutFile).parent_path()));
        path = QFileDialog::getOpenFileName(this, QStringLiteral("Scegli una LUT"), start,
                                            QStringLiteral("LUT cube (*.cube);;Tutti i file (*)"))
                   .toStdString();
    }
    if (path.empty())
        return;
    std::string error;
    if (!core::cachedCubeLut(path, &error)) {
        QMessageBox::warning(this, QStringLiteral("LUT non valida"),
                             QStringLiteral("Il file «%1» non è una LUT .cube valida:\n%2")
                                 .arg(QString::fromStdString(core::fileNameOf(path)), QString::fromStdString(error)));
        return;
    }
    edited("lut", [path](core::Transform& t) {
        t.lutFile = path;
        if (t.lutIntensity <= 0.0)
            t.lutIntensity = 1.0;  // con 0% non si vedrebbe niente
    });
}

void PropertiesPanel::animate(core::AnimGroup group, AnimAction action)
{
    if (!updating_ && onAnimationAction)
        onAnimationAction(group, action);
}

QToolButton* PropertiesPanel::resetButton(const QString& tip, const std::string& field, core::AnimGroup group,
                                          std::function<void(core::Transform&)> reset)
{
    auto* button = new QToolButton;
    button->setText(QStringLiteral("↺"));
    button->setToolTip(tip);
    button->setAutoRaise(true);
    button->setFixedSize(18, 18);
    button->setObjectName(QString::fromStdString(field) + QStringLiteral("Ripristina"));
    connect(button, &QToolButton::clicked, this, [this, field, group, reset] {
        // Con un'animazione il ripristino la spegne (valori di base): non è una modifica che mette una chiave.
        if (groupAnimated_[static_cast<std::size_t>(group)])
            animate(group, AnimAction::Reset);
        else
            edited(field + "_ripristina", reset);
    });
    return button;
}

PropertiesPanel::SpeedControls PropertiesPanel::buildSpeedBox()
{
    SpeedControls controls;
    controls.box = new QWidget;
    auto* root = new QVBoxLayout(controls.box);
    root->setContentsMargins(0, 0, 0, 4);
    root->setSpacing(2);
    auto* heading = new QLabel(QStringLiteral("Velocità"));
    {
        QFont bold = heading->font();
        bold.setBold(true);
        heading->setFont(bold);
    }
    root->addWidget(heading);
    auto* line = new QHBoxLayout;
    line->setSpacing(4);
    controls.spin = new QDoubleSpinBox;
    controls.spin->setObjectName(QStringLiteral("velocita"));
    controls.spin->setRange(core::kMinSpeed * 100.0, core::kMaxSpeed * 100.0);
    controls.spin->setDecimals(1);
    controls.spin->setSingleStep(5.0);
    controls.spin->setSuffix(QStringLiteral(" %"));
    controls.spin->setKeyboardTracking(false);  // si applica con Invio o uscendo dal campo
    controls.spin->setFixedWidth(80);
    controls.spin->setFixedHeight(20);
    controls.spin->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    controls.spin->setToolTip(QStringLiteral("Velocità del pezzo: 100% normale, 50% rallentatore, 200% doppia velocità (da 10% a 1000%)"));
    line->addWidget(controls.spin);
    QDoubleSpinBox* spin = controls.spin;
    connect(spin, &QDoubleSpinBox::valueChanged, this, [this](double percent) {
        if (!updating_ && onSpeedEdit)
            onSpeedEdit(percent / 100.0, std::nullopt);
    });
    // Valori comuni.
    for (const double factor : {0.25, 0.5, 1.0, 2.0, 4.0, 8.0}) {
        auto* button = new QToolButton;
        button->setText(QStringLiteral("%1x").arg(factor));
        button->setAutoRaise(true);
        button->setFixedHeight(20);
        button->setToolTip(QStringLiteral("Velocità %1x").arg(factor));
        connect(button, &QToolButton::clicked, this, [this, factor] {
            if (!updating_ && onSpeedEdit)
                onSpeedEdit(factor, std::nullopt);
        });
        line->addWidget(button);
    }
    line->addStretch(1);
    root->addLayout(line);
    controls.reverse = new QCheckBox(QStringLiteral("Inverti"));
    controls.reverse->setObjectName(QStringLiteral("inverti"));
    controls.reverse->setToolTip(QStringLiteral("Il pezzo va al contrario (video e audio)"));
    connect(controls.reverse, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_ && onSpeedEdit)
            onSpeedEdit(std::nullopt, on);
    });
    root->addWidget(controls.reverse);
    controls.keepPitch = new QCheckBox(QStringLiteral("Mantieni intonazione"));
    controls.keepPitch->setObjectName(QStringLiteral("mantieniIntonazione"));
    controls.keepPitch->setToolTip(QStringLiteral("L'audio più lento o più veloce mantiene l'intonazione del file. Spenta, cambia con la velocità, come un disco"));
    connect(controls.keepPitch, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_ && onAudioSpeedEdit)
            onAudioSpeedEdit(on, std::nullopt);
    });
    root->addWidget(controls.keepPitch);
    controls.muteReversed = new QCheckBox(QStringLiteral("Silenzia l'audio se inverso"));
    controls.muteReversed->setObjectName(QStringLiteral("silenziaInverso"));
    controls.muteReversed->setToolTip(QStringLiteral("Con «Inverti» il pezzo non ha audio (altrimenti si sente al contrario)"));
    connect(controls.muteReversed, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_ && onAudioSpeedEdit)
            onAudioSpeedEdit(std::nullopt, on);
    });
    root->addWidget(controls.muteReversed);
    return controls;
}

void PropertiesPanel::setSpeedControls(SpeedControls& controls, double speed, bool reverse, const core::AudioSpeedOptions& options)
{
    updating_ = true;
    {
        const QSignalBlocker blockSpin(controls.spin);
        controls.spin->setValue(speed * 100.0);
    }
    {
        const QSignalBlocker blockReverse(controls.reverse);
        controls.reverse->setChecked(reverse);
    }
    {
        const QSignalBlocker blockPitch(controls.keepPitch);
        controls.keepPitch->setChecked(options.keepPitch);
        const QSignalBlocker blockMute(controls.muteReversed);
        controls.muteReversed->setChecked(options.muteWhenReversed);
    }
    updating_ = false;
}

void PropertiesPanel::showSpeed(double speed, bool reverse, const core::AudioSpeedOptions& options)
{
    setSpeedControls(speedVideo_, speed, reverse, options);
    speedVideo_.box->show();
}

void PropertiesPanel::showAudioSpeed(double speed, bool reverse, const core::AudioSpeedOptions& options)
{
    setSpeedControls(speedAudio_, speed, reverse, options);
    setColorAvailable(false, kColorNeedsClip);
    stack_->setCurrentWidget(audioPage_);
}

bool PropertiesPanel::showingAudioSpeed() const
{
    return stack_->currentWidget() == audioPage_;
}

QWidget* PropertiesPanel::buildTransformPage()
{
    auto* page = new QWidget;
    auto* root = new QVBoxLayout(page);
    root->setContentsMargins(6, 4, 6, 4);
    root->setSpacing(2);
    // Testo un po' più piccolo in tutta la pagina.
    {
        QFont small = page->font();
        small.setPointSizeF(std::max(7.0, small.pointSizeF() - 1.0));
        page->setFont(small);
    }

    body_ = page;
    speedVideo_ = buildSpeedBox();
    speedVideo_.box->hide();
    root->addWidget(speedVideo_.box);
    textHeading_ = new QLabel(QStringLiteral("Trasforma"));
    {
        QFont bold = textHeading_->font();
        bold.setBold(true);
        textHeading_->setFont(bold);
    }
    textHeading_->hide();
    root->addWidget(textHeading_);
    countNote_ = new QLabel;
    countNote_->setWordWrap(true);
    root->addWidget(countNote_);

    // Adatta / Riempi / Ripristina tutto.
    auto* quick = new QHBoxLayout;
    auto* fit = new QPushButton(QStringLiteral("Adatta"));
    fit->setToolTip(QStringLiteral("Scala 100%: tutta l'immagine nel fotogramma (bande nere se le proporzioni sono diverse)"));
    auto* fill = new QPushButton(QStringLiteral("Riempi"));
    fill->setToolTip(QStringLiteral("Ingrandisce l'immagine fino a riempire il fotogramma (i bordi in eccesso restano fuori)"));
    auto* all = new QPushButton(QStringLiteral("Ripristina tutto"));
    fitButton_ = fit;
    fillButton_ = fill;
    for (QPushButton* button : {fit, fill, all})
        button->setFixedHeight(22);
    quick->addWidget(fit);
    quick->addWidget(fill);
    quick->addWidget(all);
    root->addLayout(quick);
    // Preset di animazione: zoom lento, panoramica, dissolvenze (menu; l'animazione si può poi ritoccare con i rombi).
    presetButton_ = new QToolButton;
    presetButton_->setObjectName(QStringLiteral("presetAnimazione"));
    presetButton_->setText(QStringLiteral("Animazione ▾"));
    presetButton_->setPopupMode(QToolButton::InstantPopup);
    presetButton_->setToolTip(QStringLiteral("Animazioni pronte per il pezzo o la scritta scelti: zoom lento, panoramica, dissolvenze, entrate e uscite. Poi si ritoccano con i rombi."));
    presetButton_->setFixedHeight(22);
    presetButton_->setEnabled(false);
    auto* presetMenu = new QMenu(presetButton_);
    for (int i = 0; i < core::kAnimPresetCount; ++i) {
        const auto preset = static_cast<core::AnimPreset>(i);
        QAction* action = presetMenu->addAction(QString::fromUtf8(core::animPresetName(preset)));
        connect(action, &QAction::triggered, this, [this, preset] {
            if (!updating_ && onAnimationPreset)
                onAnimationPreset(preset);
        });
        if (preset == core::AnimPreset::PanLeft || preset == core::AnimPreset::PanRight)
            panActions_.push_back(action);  // (per una scritta non hanno senso)
        if (preset == core::AnimPreset::ZoomOut || preset == core::AnimPreset::PanRight || preset == core::AnimPreset::FadeOut
            || preset == core::AnimPreset::PopIn)
            presetMenu->addSeparator();
    }
    presetButton_->setMenu(presetMenu);
    root->addWidget(presetButton_);
    mini_ = new AnimMiniTimeline;
    root->addWidget(mini_);
    connect(fit, &QPushButton::clicked, this, [this] {
        if (!updating_ && onFit)
            onFit(false);
    });
    connect(fill, &QPushButton::clicked, this, [this] {
        if (!updating_ && onFit)
            onFit(true);
    });
    connect(all, &QPushButton::clicked, this, [this] {
        if (std::any_of(groupAnimated_.begin(), groupAnimated_.end(), [](bool animated) { return animated; }))
            animate(core::AnimGroup::Scale, AnimAction::ResetAll);
        else
            edited("tutto", [](core::Transform& t) { t = core::Transform{}; });
    });

    const auto group = [&](const QString& title, const std::string& field, core::AnimGroup animGroup,
                           std::function<void(core::Transform&)> reset, QVBoxLayout* into = nullptr) {
        // Una sezione senza riquadro: una riga sottile sopra, poi il titolo (con il ripristino a destra) e i campi.
        // Con `into` (la scheda «Colore») la sezione sta in quel layout, senza la riga sopra.
        QVBoxLayout* target = into != nullptr ? into : root;
        if (into == nullptr) {
            auto* separator = new QFrame;
            separator->setFrameShape(QFrame::HLine);
            separator->setFrameShadow(QFrame::Plain);
            separator->setEnabled(false);
            root->addSpacing(2);
            root->addWidget(separator);
        }
        auto* section = new QWidget;
        auto* v = new QVBoxLayout(section);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(2);
        auto* header = new QHBoxLayout;
        auto* heading = new QLabel(title);
        QFont bold = heading->font();
        bold.setBold(true);
        heading->setFont(bold);
        header->addWidget(heading);
        header->addStretch(1);
        // Fotogrammi chiave: freccia indietro, rombo, freccia avanti.
        AnimButtons& anim = animButtons_[static_cast<std::size_t>(animGroup)];
        const auto small = [&](const QString& text, const QString& tip, const char* name) {
            auto* button = new QToolButton;
            button->setText(text);
            button->setToolTip(tip);
            button->setAutoRaise(true);
            button->setFixedSize(18, 18);
            button->setObjectName(QString::fromLatin1(name) + QString::number(static_cast<int>(animGroup)));
            return button;
        };
        anim.prev = small(QStringLiteral("◀"), QStringLiteral("Vai al fotogramma chiave prima"), "chiavePrima");
        anim.key = small(QStringLiteral("◇"), QStringLiteral("Anima %1: mette un fotogramma chiave sul cursore").arg(title.toLower()), "chiave");
        anim.next = small(QStringLiteral("▶"), QStringLiteral("Vai al fotogramma chiave dopo"), "chiaveDopo");
        connect(anim.prev, &QToolButton::clicked, this, [this, animGroup] { animate(animGroup, AnimAction::PrevKey); });
        connect(anim.key, &QToolButton::clicked, this, [this, animGroup] { animate(animGroup, AnimAction::ToggleKey); });
        connect(anim.next, &QToolButton::clicked, this, [this, animGroup] { animate(animGroup, AnimAction::NextKey); });
        header->addWidget(anim.prev);
        header->addWidget(anim.key);
        header->addWidget(anim.next);
        anim.prev->setEnabled(false);
        anim.key->setEnabled(false);
        anim.next->setEnabled(false);
        header->addWidget(resetButton(QStringLiteral("Ripristina %1").arg(title.toLower()), field, animGroup, std::move(reset)));
        v->addLayout(header);
        target->addWidget(section);
        return v;
    };

    // Scala
    QVBoxLayout* scale = group(QStringLiteral("Scala"), "scala", core::AnimGroup::Scale, [](core::Transform& t) { t.scaleX = t.scaleY = 1.0; });
    scaleX_ = addRow(scale, QStringLiteral("Larghezza"), core::kMinScale * 100.0, core::kMaxScale * 100.0, 1.0, 1,
                     QStringLiteral(" %"), 1, 400, 1.0, "scalaX");
    linked_ = new QCheckBox(QStringLiteral("Proporzionale"));
    linked_->setObjectName(QStringLiteral("proporzionale"));
    linked_->setChecked(true);
    linked_->setToolTip(QStringLiteral("Larghezza e altezza cambiano insieme"));
    scale->addWidget(linked_);
    scaleY_ = addRow(scale, QStringLiteral("Altezza"), core::kMinScale * 100.0, core::kMaxScale * 100.0, 1.0, 1,
                     QStringLiteral(" %"), 1, 400, 1.0, "scalaY");
    connect(scaleX_.spin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        const bool both = linked_->isChecked();
        edited("scala", [v, both](core::Transform& t) {
            t.scaleX = v / 100.0;
            if (both)
                t.scaleY = v / 100.0;
        });
    });
    connect(scaleY_.spin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        const bool both = linked_->isChecked();
        edited("scala", [v, both](core::Transform& t) {
            t.scaleY = v / 100.0;
            if (both)
                t.scaleX = v / 100.0;
        });
    });

    // Posizione
    QVBoxLayout* position = group(QStringLiteral("Posizione"), "posizione", core::AnimGroup::Position, [](core::Transform& t) { t.posX = t.posY = 0.0; });
    posX_ = addRow(position, QStringLiteral("X"), -core::kMaxPosition, core::kMaxPosition, 1.0, 1, QStringLiteral(" px"), 0, 0, 1.0, "posizioneX");
    posY_ = addRow(position, QStringLiteral("Y"), -core::kMaxPosition, core::kMaxPosition, 1.0, 1, QStringLiteral(" px"), 0, 0, 1.0, "posizioneY");
    posX_.spin->setToolTip(QStringLiteral("Dal centro del fotogramma: positiva verso destra"));
    posY_.spin->setToolTip(QStringLiteral("Dal centro del fotogramma: positiva verso il basso"));
    connect(posX_.spin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (textMode_ && !updating_ && onTextPosition)
            onTextPosition(true, v);
        else
            edited("posizioneX", [v](core::Transform& t) { t.posX = v; });
    });
    connect(posY_.spin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (textMode_ && !updating_ && onTextPosition)
            onTextPosition(false, v);
        else
            edited("posizioneY", [v](core::Transform& t) { t.posY = v; });
    });

    // Rotazione
    QVBoxLayout* rotation = group(QStringLiteral("Rotazione"), "rotazione", core::AnimGroup::Rotation, [](core::Transform& t) { t.rotation = 0.0; });
    rotation_ = addRow(rotation, QStringLiteral("Angolo"), -core::kMaxRotation, core::kMaxRotation, 0.5, 1, QStringLiteral(" °"), -180, 180, 1.0, "rotazione");
    rotation_.spin->setToolTip(QStringLiteral("Gradi, in senso orario se positivi"));
    connect(rotation_.spin, &QDoubleSpinBox::valueChanged, this, [this](double v) { edited("rotazione", [v](core::Transform& t) { t.rotation = v; }); });

    // Ritaglio
    QVBoxLayout* crop = group(QStringLiteral("Ritaglio"), "ritaglio", core::AnimGroup::Crop, [](core::Transform& t) {
        t.cropLeft = t.cropRight = t.cropTop = t.cropBottom = 0.0;
    });
    const auto cropRow = [&](Row& row, const QString& label, const char* name, double core::Transform::*member) {
        row = addRow(crop, label, 0.0, core::kMaxCrop * 100.0, 0.5, 1, QStringLiteral(" %"), 0, 99, 1.0, name);
        connect(row.spin, &QDoubleSpinBox::valueChanged, this, [this, name, member](double v) {
            edited(name, [v, member](core::Transform& t) { t.*member = v / 100.0; });
        });
    };
    cropRow(cropLeft_, QStringLiteral("Sinistra"), "ritaglioSinistra", &core::Transform::cropLeft);
    cropRow(cropRight_, QStringLiteral("Destra"), "ritaglioDestra", &core::Transform::cropRight);
    cropRow(cropTop_, QStringLiteral("Alto"), "ritaglioAlto", &core::Transform::cropTop);
    cropRow(cropBottom_, QStringLiteral("Basso"), "ritaglioBasso", &core::Transform::cropBottom);
    // (separatore e sezione sono gli ultimi due widget aggiunti a `root`: servono per nasconderli per le scritte)
    cropSection_ = root->itemAt(root->count() - 1)->widget();
    cropSeparator_ = root->itemAt(root->count() - 2)->widget();

    // Aspetto
    QVBoxLayout* look = group(QStringLiteral("Aspetto"), "aspetto", core::AnimGroup::Opacity, [](core::Transform& t) {
        t.opacity = 1.0;
        t.flipHorizontal = t.flipVertical = false;
    });
    opacity_ = addRow(look, QStringLiteral("Opacità"), 0.0, 100.0, 1.0, 0, QStringLiteral(" %"), 0, 100, 1.0, "opacita");
    connect(opacity_.spin, &QDoubleSpinBox::valueChanged, this, [this](double v) { edited("opacita", [v](core::Transform& t) { t.opacity = v / 100.0; }); });
    auto* flips = new QHBoxLayout;
    flipH_ = new QToolButton;
    flipH_->setText(QStringLiteral("Specchia ↔"));
    flipH_->setCheckable(true);
    flipH_->setToolTip(QStringLiteral("Specchia in orizzontale"));
    flipV_ = new QToolButton;
    flipV_->setText(QStringLiteral("Specchia ↕"));
    flipV_->setCheckable(true);
    flipV_->setToolTip(QStringLiteral("Specchia in verticale"));
    flips->addWidget(flipH_);
    flips->addWidget(flipV_);
    flips->addStretch(1);
    look->addLayout(flips);
    connect(flipH_, &QToolButton::toggled, this, [this](bool on) { edited("specchioOrizzontale", [on](core::Transform& t) { t.flipHorizontal = on; }); });
    connect(flipV_, &QToolButton::toggled, this, [this](bool on) { edited("specchioVerticale", [on](core::Transform& t) { t.flipVertical = on; }); });

    // Colore: esposizione, contrasto, saturazione, temperatura, tinta (0 = nessuna correzione), con un rombo per tutta la sezione.
    // Il ripristino azzera i cinque valori (e l'animazione, se c'è).
    {
        // La scheda «Colore» (accanto a Proprietà e Mixer): un messaggio quando non c'è un pezzo di cui correggere il colore, altrimenti
        // la sezione qui sotto. I controlli restano di questo pannello: stesse modifiche, stessi rombi, stesso Annulla.
        colorPage_ = new QWidget(this);
        colorPage_->hide();
        colorPage_->setObjectName(QStringLiteral("schedaColore"));
        auto* colorPageLayout = new QVBoxLayout(colorPage_);
        colorPageLayout->setContentsMargins(0, 0, 0, 0);
        colorStack_ = new QStackedWidget;
        colorMessage_ = new QLabel;
        colorMessage_->setWordWrap(true);
        colorMessage_->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
        colorMessage_->setMargin(12);
        colorStack_->addWidget(colorMessage_);
        auto* colorScroll = new QScrollArea;
        colorScroll->setWidgetResizable(true);
        colorScroll->setFrameShape(QFrame::NoFrame);
        auto* colorBody = new QWidget;
        colorBody->setFont(page->font());
        auto* colorRoot = new QVBoxLayout(colorBody);
        colorRoot->setContentsMargins(6, 4, 6, 4);
        colorRoot->setSpacing(2);
        colorScroll->setWidget(colorBody);
        colorStack_->addWidget(colorScroll);
        colorControls_ = colorScroll;
        colorPageLayout->addWidget(colorStack_);
        setColorAvailable(false, kColorNeedsClip);

        QVBoxLayout* v = group(QStringLiteral("Colore"), "colore", core::AnimGroup::Color, [](core::Transform& t) { core::resetColor(t); }, colorRoot);
        colorRoot->addStretch(1);
        // I fotogrammi chiave del colore, sotto il titolo (la mini linea di Proprietà mostra quelli delle altre trasformazioni).
        miniColor_ = new AnimMiniTimeline;
        v->addWidget(miniColor_);

        // I look pronti: un menu che sostituisce tutta la correzione colore (si ritocca poi coi comandi sotto).
        auto* presetColor = new QToolButton;
        presetColor->setObjectName(QStringLiteral("presetColore"));
        presetColor->setText(QStringLiteral("Look ▾"));
        presetColor->setPopupMode(QToolButton::InstantPopup);
        presetColor->setToolTip(QStringLiteral("Look pronti: sostituiscono tutta la correzione colore del pezzo, che si ritocca poi coi comandi qui sotto"));
        auto* presetMenu = new QMenu(presetColor);
        const std::vector<core::ColorPreset>& presets = core::colorPresets();
        for (std::size_t i = 0; i < presets.size(); ++i) {
            QAction* action = presetMenu->addAction(QString::fromStdString(presets[i].name));
            connect(action, &QAction::triggered, this, [this, i] { edited("preset", [i](core::Transform& t) { core::applyColorPreset(t, i); }); });
        }
        presetColor->setMenu(presetMenu);
        v->addWidget(presetColor, 0, Qt::AlignLeft);

        exposure_ = addRow(v, QStringLiteral("Esposizione"), -core::kMaxExposure, core::kMaxExposure, 0.05, 2, QStringLiteral(" EV"),
                           -40, 40, 10.0, "esposizione");
        exposure_.spin->setToolTip(QStringLiteral("In stop: +1 raddoppia la luce, -1 la dimezza"));
        connect(exposure_.spin, &QDoubleSpinBox::valueChanged, this, [this](double value) {
            edited("esposizione", [value](core::Transform& t) { t.exposure = value; });
        });
        const auto percentRow = [&](Row& row, const QString& label, const char* name, double core::Transform::*member, const QString& tip) {
            row = addRow(v, label, -100.0, 100.0, 1.0, 0, QStringLiteral(" %"), -100, 100, 1.0, name);
            row.spin->setToolTip(tip);
            connect(row.spin, &QDoubleSpinBox::valueChanged, this, [this, name, member](double value) {
                edited(name, [value, member](core::Transform& t) { t.*member = value / 100.0; });
            });
        };
        percentRow(contrast_, QStringLiteral("Contrasto"), "contrasto", &core::Transform::contrast,
                   QStringLiteral("-100% tutto grigio, +100% contrasto molto alto"));
        percentRow(saturation_, QStringLiteral("Saturazione"), "saturazione", &core::Transform::saturation,
                   QStringLiteral("-100% bianco e nero, +100% colori al doppio"));
        percentRow(temperature_, QStringLiteral("Temperatura"), "temperatura", &core::Transform::temperature,
                   QStringLiteral("Negativa più fredda (blu), positiva più calda (arancio)"));
        percentRow(tint_, QStringLiteral("Tinta"), "tinta", &core::Transform::tint,
                   QStringLiteral("Negativa verso il verde, positiva verso il magenta"));
        percentRow(shadows_, QStringLiteral("Ombre"), "ombre", &core::Transform::shadows,
                   QStringLiteral("Positive schiariscono le parti scure, negative le scuriscono (nero e bianco restano)"));
        percentRow(highlights_, QStringLiteral("Luci"), "luci", &core::Transform::highlights,
                   QStringLiteral("Positive schiariscono le parti chiare, negative le scuriscono (nero e bianco restano)"));

        // Gli scope (due, uno sopra l'altro) del pezzo che si sta correggendo, sopra le ruote.
        scopes_ = new ScopePanel;
        scopes_->setObjectName(QStringLiteral("scope"));
        v->addWidget(scopes_);

        // Le tre ruote: ombre (lift), mezzitoni (gamma), luci (gain). Ognuna ha la ruota della tinta e il livello del tono.
        auto* wheels = new QHBoxLayout;
        wheels->setSpacing(6);
        const auto wheel = [&](Wheel& w, const QString& title, const QString& tip, const char* name, core::ColorWheel core::Transform::*member) {
            auto* column = new QVBoxLayout;
            column->setSpacing(1);
            auto* caption = new QLabel(title);
            caption->setAlignment(Qt::AlignHCenter);
            caption->setToolTip(tip);
            column->addWidget(caption);
            w.widget = new ColorWheelWidget;
            w.widget->setObjectName(QString::fromLatin1(name));
            column->addWidget(w.widget, 0, Qt::AlignHCenter);
            w.level = new QDoubleSpinBox;
            w.level->setObjectName(QString::fromLatin1(name) + QStringLiteral("Livello"));
            w.level->setRange(-100.0, 100.0);
            w.level->setDecimals(0);
            w.level->setSuffix(QStringLiteral(" %"));
            w.level->setKeyboardTracking(false);
            w.level->setFixedWidth(64);
            w.level->setFixedHeight(20);
            w.level->setButtonSymbols(QAbstractSpinBox::NoButtons);
            w.level->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            w.level->setToolTip(tip + QStringLiteral(": livello del tono (negativo più scuro, positivo più chiaro)"));
            column->addWidget(w.level, 0, Qt::AlignHCenter);
            wheels->addLayout(column, 1);
            const std::string field = name;
            w.widget->onChanged = [this, field, member](double x, double y) {
                edited(field, [x, y, member](core::Transform& t) {
                    (t.*member).x = x;
                    (t.*member).y = y;
                });
            };
            connect(w.level, &QDoubleSpinBox::valueChanged, this, [this, field, member](double value) {
                edited(field + "Livello", [value, member](core::Transform& t) { (t.*member).level = value / 100.0; });
            });
        };
        wheel(lift_, QStringLiteral("Ombre"), QStringLiteral("Lift: la tinta e il livello delle parti scure"), "lift", &core::Transform::lift);
        wheel(gamma_, QStringLiteral("Mezzitoni"), QStringLiteral("Gamma: la tinta e il livello dei toni di mezzo"), "gamma", &core::Transform::gamma);
        wheel(gain_, QStringLiteral("Luci"), QStringLiteral("Gain: la tinta e il livello delle parti chiare"), "gain", &core::Transform::gain);
        v->addLayout(wheels);

        // La LUT .cube: un file di colori (look pronti, di solito scaricati) con la sua intensità.
        auto* lutLine = new QHBoxLayout;
        lutLine->setSpacing(4);
        auto* lutCaption = new QLabel(QStringLiteral("LUT"));
        lutCaption->setFixedWidth(70);
        lutLine->addWidget(lutCaption);
        lutButton_ = new QPushButton(QStringLiteral("Scegli…"));
        lutButton_->setObjectName(QStringLiteral("lutScegli"));
        lutButton_->setFixedHeight(20);
        lutButton_->setToolTip(QStringLiteral("Sceglie un file .cube (LUT) da applicare dopo le altre correzioni"));
        lutLine->addWidget(lutButton_, 1);
        lutRemove_ = new QToolButton;
        lutRemove_->setText(QStringLiteral("✕"));
        lutRemove_->setObjectName(QStringLiteral("lutTogli"));
        lutRemove_->setAutoRaise(true);
        lutRemove_->setFixedSize(18, 18);
        lutRemove_->setToolTip(QStringLiteral("Toglie la LUT"));
        lutRemove_->setEnabled(false);
        lutLine->addWidget(lutRemove_);
        v->addLayout(lutLine);
        lutIntensity_ = addRow(v, QStringLiteral("Intensità"), 0.0, 100.0, 1.0, 0, QStringLiteral(" %"), 0, 100, 1.0, "lutIntensita");
        lutIntensity_.spin->setToolTip(QStringLiteral("Quanto vale la LUT: 0% niente, 100% tutta"));
        connect(lutButton_, &QPushButton::clicked, this, [this] { chooseLut(); });
        connect(lutRemove_, &QToolButton::clicked, this, [this] { edited("lut", [](core::Transform& t) { t.lutFile.clear(); }); });
        connect(lutIntensity_.spin, &QDoubleSpinBox::valueChanged, this, [this](double value) {
            edited("lutIntensita", [value](core::Transform& t) { t.lutIntensity = value / 100.0; });
        });

        // Le curve RGB: un pulsante apre l'editor (quattro canali e il quadrato con la curva); chiuso non occupa posto.
        curvesToggle_ = new QToolButton;
        curvesToggle_->setObjectName(QStringLiteral("curveMostra"));
        curvesToggle_->setText(QStringLiteral("▸ Curve RGB"));
        curvesToggle_->setCheckable(true);
        curvesToggle_->setAutoRaise(true);
        curvesToggle_->setToolTip(QStringLiteral("Mostra l'editor delle curve (master, rosso, verde, blu), dopo la LUT"));
        v->addWidget(curvesToggle_);
        curvesBox_ = new QWidget;
        curvesBox_->setVisible(false);
        auto* curvesLayout = new QVBoxLayout(curvesBox_);
        curvesLayout->setContentsMargins(0, 0, 0, 0);
        curvesLayout->setSpacing(2);
        auto* channels = new QHBoxLayout;
        channels->setSpacing(2);
        curveEditor_ = new CurveEditorWidget;
        curveEditor_->setObjectName(QStringLiteral("curveEditor"));
        static const char* const channelNames[core::kCurveCount] = {"curvaMaster", "curvaRosso", "curvaVerde", "curvaBlu"};
        static const char* const channelTexts[core::kCurveCount] = {"RGB", "R", "G", "B"};
        for (int i = 0; i < core::kCurveCount; ++i) {
            auto* button = new QToolButton;
            button->setObjectName(QString::fromLatin1(channelNames[i]));
            button->setText(QString::fromLatin1(channelTexts[i]));
            button->setCheckable(true);
            button->setAutoExclusive(true);
            button->setChecked(i == 0);
            button->setAutoRaise(true);
            button->setFixedHeight(20);
            button->setToolTip(QStringLiteral("Curva %1").arg(QString::fromUtf8(core::curveChannelName(static_cast<core::CurveChannel>(i)))));
            curveChannels_[static_cast<std::size_t>(i)] = button;
            channels->addWidget(button);
            connect(button, &QToolButton::clicked, this, [this, i] { curveEditor_->setChannel(static_cast<core::CurveChannel>(i)); });
        }
        channels->addStretch(1);
        auto* resetCurve = new QToolButton;
        resetCurve->setObjectName(QStringLiteral("curvaRipristina"));
        resetCurve->setText(QStringLiteral("↺"));
        resetCurve->setAutoRaise(true);
        resetCurve->setFixedSize(18, 18);
        resetCurve->setToolTip(QStringLiteral("Riporta la curva scelta alla diagonale"));
        channels->addWidget(resetCurve);
        curvesLayout->addLayout(channels);
        curvesLayout->addWidget(curveEditor_, 0, Qt::AlignHCenter);
        v->addWidget(curvesBox_);
        connect(curvesToggle_, &QToolButton::toggled, this, [this](bool on) {
            curvesBox_->setVisible(on);
            curvesToggle_->setText(on ? QStringLiteral("▾ Curve RGB") : QStringLiteral("▸ Curve RGB"));
        });
        connect(resetCurve, &QToolButton::clicked, this, [this] { curveEditor_->resetCurrent(); });
        curveEditor_->onChanged = [this](const core::ColorCurves& curves) {
            edited("curve", [curves](core::Transform& t) { t.curves = curves; });
        };
    }

    root->addStretch(1);
    return page;
}

QWidget* PropertiesPanel::buildTransitionPage()
{
    auto* page = new QWidget;
    auto* root = new QVBoxLayout(page);
    root->setContentsMargins(6, 4, 6, 4);
    root->setSpacing(2);
    auto* title = new QLabel(QStringLiteral("<b>Transizione</b>"));
    root->addWidget(title);
    auto* form = new QFormLayout;
    root->addLayout(form);
    transitionType_ = new QComboBox;
    transitionType_->setObjectName(QStringLiteral("transizioneTipo"));
    for (const core::Transition* transition : core::transitionRegistry())
        transitionType_->addItem(QString::fromUtf8(transition->name()), QString::fromUtf8(transition->id()));
    form->addRow(QStringLiteral("Tipo"), transitionType_);
    transitionDirection_ = new QComboBox;
    transitionDirection_->setObjectName(QStringLiteral("transizioneDirezione"));
    transitionDirection_->addItem(QStringLiteral("Verso sinistra"), static_cast<int>(core::TransitionDirection::Left));
    transitionDirection_->addItem(QStringLiteral("Verso destra"), static_cast<int>(core::TransitionDirection::Right));
    transitionDirection_->addItem(QStringLiteral("Verso l'alto"), static_cast<int>(core::TransitionDirection::Up));
    transitionDirection_->addItem(QStringLiteral("Verso il basso"), static_cast<int>(core::TransitionDirection::Down));
    form->addRow(QStringLiteral("Direzione"), transitionDirection_);
    transitionDuration_ = new QDoubleSpinBox;
    transitionDuration_->setObjectName(QStringLiteral("transizioneDurata"));
    transitionDuration_->setDecimals(2);
    transitionDuration_->setFixedWidth(70);
    transitionDuration_->setFixedHeight(20);
    transitionDuration_->setButtonSymbols(QAbstractSpinBox::NoButtons);
    transitionDuration_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    transitionDuration_->setSingleStep(0.1);
    transitionDuration_->setSuffix(QStringLiteral(" s"));
    transitionDuration_->setToolTip(QStringLiteral("Al massimo quanto permettono i due pezzi e il video che c'è oltre i loro bordi"));
    form->addRow(QStringLiteral("Durata"), transitionDuration_);
    transitionAudio_ = new QCheckBox(QStringLiteral("Dissolvenza incrociata anche dell'audio"));
    transitionAudio_->setObjectName(QStringLiteral("transizioneAudio"));
    root->addWidget(transitionAudio_);
    transitionHint_ = new QLabel;
    transitionHint_->setWordWrap(true);
    root->addWidget(transitionHint_);
    root->addStretch(1);

    connect(transitionType_, &QComboBox::currentIndexChanged, this, [this](int) {
        const core::Transition* chosen = core::findTransition(transitionType_->currentData().toString().toStdString());
        transitionDirection_->setEnabled(chosen != nullptr && chosen->usesDirection());
        transitionEdited("tipo");
    });
    connect(transitionDirection_, &QComboBox::currentIndexChanged, this, [this](int) { transitionEdited("direzione"); });
    connect(transitionDuration_, &QDoubleSpinBox::valueChanged, this, [this](double) { transitionEdited("durata"); });
    connect(transitionAudio_, &QCheckBox::toggled, this, [this](bool) { transitionEdited("audio"); });
    return page;
}

void PropertiesPanel::transitionEdited(const std::string& field)
{
    if (updating_ || !onTransitionEdit)
        return;
    core::TransitionParams params;
    params.direction = static_cast<core::TransitionDirection>(transitionDirection_->currentData().toInt());
    onTransitionEdit(transitionType_->currentData().toString().toStdString(), params, transitionDuration_->value(),
                     transitionAudio_->isChecked(), field);
}

void PropertiesPanel::showTransitionClip(const core::TransitionClip& clip, double minDuration, double maxDuration)
{
    updating_ = true;
    {
        const QSignalBlocker a(transitionType_);
        const QSignalBlocker b(transitionDirection_);
        const QSignalBlocker c(transitionDuration_);
        const QSignalBlocker d(transitionAudio_);
        const int type = transitionType_->findData(QString::fromUtf8(clip.type.c_str()));
        if (type >= 0 && transitionType_->currentIndex() != type)
            transitionType_->setCurrentIndex(type);
        const int direction = transitionDirection_->findData(static_cast<int>(clip.params.direction));
        if (direction >= 0 && transitionDirection_->currentIndex() != direction)
            transitionDirection_->setCurrentIndex(direction);
        const core::Transition* chosen = core::findTransition(clip.type);
        transitionDirection_->setEnabled(chosen != nullptr && chosen->usesDirection());
        maxDuration = std::max(minDuration, maxDuration);
        if (std::abs(transitionDuration_->minimum() - minDuration) > 1e-9 || std::abs(transitionDuration_->maximum() - maxDuration) > 1e-9)
            transitionDuration_->setRange(minDuration, maxDuration);
        const double duration = std::min(clip.duration, maxDuration);
        if (std::abs(transitionDuration_->value() - duration) > 1e-9)
            transitionDuration_->setValue(duration);
        if (transitionAudio_->isChecked() != clip.crossfadeAudio)
            transitionAudio_->setChecked(clip.crossfadeAudio);
    }
    updating_ = false;
    setColorAvailable(false, kColorNeedsClip);
    stack_->setCurrentWidget(transitionPage_);
}

bool PropertiesPanel::showingTransitionClip() const
{
    return stack_->currentWidget() == transitionPage_;
}

void PropertiesPanel::setColorAvailable(bool available, const QString& message)
{
    if (colorStack_ == nullptr)
        return;
    colorMessage_->setText(message);
    colorStack_->setCurrentWidget(available ? colorControls_ : static_cast<QWidget*>(colorMessage_));
}

void PropertiesPanel::setKeyMarks(double from, double to, double cursor, const std::vector<AnimMiniTimeline::Mark>& marks, bool reversed)
{
    std::vector<AnimMiniTimeline::Mark> others;
    std::vector<AnimMiniTimeline::Mark> color;
    for (const AnimMiniTimeline::Mark& mark : marks)
        (mark.group == core::AnimGroup::Color ? color : others).push_back(mark);
    mini_->setData(from, to, cursor, std::move(others), reversed);
    miniColor_->setData(from, to, cursor, std::move(color), reversed);
}

void PropertiesPanel::showNothing(const QString& message)
{
    setColorAvailable(false, kColorNeedsClip);
    message_->setText(message);
    stack_->setCurrentWidget(message_);
}

bool PropertiesPanel::showingTransform() const
{
    return stack_->currentWidget() == transformPage_;
}

void PropertiesPanel::setTextPage(QWidget* page)
{
    textPage_ = page;
    stack_->addWidget(page);
}

void PropertiesPanel::showText()
{
    setColorAvailable(false, kColorNeedsClip);
    if (textPage_ != nullptr)
        stack_->setCurrentWidget(textPage_);
}

bool PropertiesPanel::showingText() const
{
    return textPage_ != nullptr && stack_->currentWidget() == textPage_;
}

core::Transform PropertiesPanel::transform() const
{
    return shown_;
}

void PropertiesPanel::showTransform(const core::Transform& t, int count)
{
    showTransform(t, count, AnimationState{});
    mini_->setData(0.0, 1.0, -1.0, {});
    miniColor_->setData(0.0, 1.0, -1.0, {});
}

void PropertiesPanel::attachBody(bool toText)
{
    if (toText == textMode_ || body_ == nullptr)
        return;
    auto* editor = dynamic_cast<TextEditorPanel*>(textPage_);
    if (toText && editor == nullptr)
        return;
    auto* scroll = static_cast<QScrollArea*>(transformPage_);
    if (toText) {
        scroll->takeWidget();
        editor->setExtraSection(body_);
    } else {
        if (editor != nullptr)
            editor->takeExtraSection();
        scroll->setWidget(body_);
    }
    textMode_ = toText;
    // La posizione: in px dal centro per i pezzi video, in % del fotogramma per le scritte.
    for (Row* row : {&posX_, &posY_}) {
        const QSignalBlocker block(row->spin);
        if (toText) {
            row->spin->setRange(-300.0, 400.0);
            row->spin->setDecimals(1);
            row->spin->setSuffix(QStringLiteral(" %"));
        } else {
            row->spin->setRange(-core::kMaxPosition, core::kMaxPosition);
            row->spin->setSuffix(QStringLiteral(" px"));
        }
    }
    posX_.spin->setToolTip(toText ? QStringLiteral("Dove sta la scritta nel fotogramma: 0 % è il bordo sinistro, 100 % il destro")
                                  : QStringLiteral("Dal centro del fotogramma: positiva verso destra"));
    posY_.spin->setToolTip(toText ? QStringLiteral("Dove sta la scritta nel fotogramma: 0 % è il bordo alto, 100 % il basso")
                                  : QStringLiteral("Dal centro del fotogramma: positiva verso il basso"));
    // Per le scritte: titolo «Trasforma», senza ritaglio, Adatta/Riempi e panoramiche.
    textHeading_->setVisible(toText);
    cropSeparator_->setVisible(!toText);
    cropSection_->setVisible(!toText);
    fitButton_->setVisible(!toText);
    fillButton_->setVisible(!toText);
    for (QAction* pan : panActions_)
        pan->setVisible(!toText);
    body_->show();
}

void PropertiesPanel::showTextTransform(const core::Transform& t, const AnimationState& animation, double centerX, double centerY,
                                        int frameWidth, int frameHeight)
{
    attachBody(true);
    textCenterX_ = centerX;
    textCenterY_ = centerY;
    textFrameW_ = std::max(1, frameWidth);
    textFrameH_ = std::max(1, frameHeight);
    // La posizione si mostra come nel fotogramma (in %), non come spostamento dal centro di stile.
    core::Transform shown = t;
    shown.posX = (t.posX / textFrameW_ + centerX) * 100.0;
    shown.posY = (t.posY / textFrameH_ + centerY) * 100.0;
    updateTransformControls(shown, 1, animation);
    shown_ = t;
    showText();
}

void PropertiesPanel::showTransform(const core::Transform& t, int count, const AnimationState& animation)
{
    attachBody(false);
    setColorAvailable(true, QString());
    updateTransformControls(t, count, animation);
    stack_->setCurrentWidget(transformPage_);
}

void PropertiesPanel::updateTransformControls(const core::Transform& t, int count, const AnimationState& animation)
{
    shown_ = t;
    if (speedVideo_.box != nullptr)
        speedVideo_.box->hide();  // la sezione «Velocità» la mostra showSpeed(), solo per i pezzi video
    updating_ = true;
    const auto set = [](Row& row, double value) {
        if (std::abs(row.spin->value() - value) > 1e-9) {
            const QSignalBlocker blockSpin(row.spin);
            row.spin->setValue(value);
        }
        if (row.slider != nullptr) {
            const QSignalBlocker blockSlider(row.slider);
            row.slider->setValue(static_cast<int>(std::lround(value * row.sliderScale)));
        }
    };
    set(scaleX_, t.scaleX * 100.0);
    set(scaleY_, t.scaleY * 100.0);
    set(posX_, t.posX);
    set(posY_, t.posY);
    set(rotation_, t.rotation);
    set(cropLeft_, t.cropLeft * 100.0);
    set(cropRight_, t.cropRight * 100.0);
    set(cropTop_, t.cropTop * 100.0);
    set(cropBottom_, t.cropBottom * 100.0);
    set(opacity_, t.opacity * 100.0);
    set(exposure_, t.exposure);
    set(contrast_, t.contrast * 100.0);
    set(saturation_, t.saturation * 100.0);
    set(temperature_, t.temperature * 100.0);
    set(tint_, t.tint * 100.0);
    set(shadows_, t.shadows * 100.0);
    set(highlights_, t.highlights * 100.0);
    const auto setWheel = [](Wheel& w, const core::ColorWheel& value) {
        w.widget->setPoint(value.x, value.y);
        if (std::abs(w.level->value() - value.level * 100.0) > 1e-9) {
            const QSignalBlocker block(w.level);
            w.level->setValue(value.level * 100.0);
        }
    };
    setWheel(lift_, t.lift);
    setWheel(gamma_, t.gamma);
    setWheel(gain_, t.gain);
    set(lutIntensity_, t.lutIntensity * 100.0);
    curveEditor_->setCurves(t.curves);
    for (int i = 0; i < core::kCurveCount; ++i) {
        // Un puntino sul canale che ha una curva diversa dalla diagonale.
        static const char* const texts[core::kCurveCount] = {"RGB", "R", "G", "B"};
        curveChannels_[static_cast<std::size_t>(i)]->setText(QString::fromLatin1(texts[i])
                                                             + (t.curves.curve[static_cast<std::size_t>(i)].empty() ? QString() : QStringLiteral("•")));
    }
    {
        // Il nome della LUT sul pulsante (con un avviso se il file non si legge) e il pulsante per toglierla.
        QString text = QStringLiteral("Scegli…");
        QString tip = QStringLiteral("Sceglie un file .cube (LUT) da applicare dopo le altre correzioni");
        if (!t.lutFile.empty()) {
            std::string error;
            const bool readable = core::cachedCubeLut(t.lutFile, &error) != nullptr;
            text = QString::fromStdString(core::fileNameOf(t.lutFile)) + (readable ? QString() : QStringLiteral("  ⚠"));
            tip = QString::fromStdString(t.lutFile) + (readable ? QString() : QStringLiteral("\n") + QString::fromStdString(error));
        }
        lutButton_->setText(text);
        lutButton_->setToolTip(tip);
        lutRemove_->setEnabled(!t.lutFile.empty());
    }
    {
        const QSignalBlocker a(flipH_);
        const QSignalBlocker b(flipV_);
        flipH_->setChecked(t.flipHorizontal);
        flipV_->setChecked(t.flipVertical);
    }
    // Scale diverse: la catenella si apre da sola, così non si cambia per sbaglio quella dell'altro lato.
    if (std::abs(t.scaleX - t.scaleY) > 1e-9) {
        const QSignalBlocker c(linked_);
        linked_->setChecked(false);
    }
    if (presetButton_ != nullptr)
        presetButton_->setEnabled(animation.presets);
    for (std::size_t g = 0; g < animButtons_.size(); ++g) {
        const core::GroupState& state = animation.groups[g];
        groupAnimated_[g] = state.animated;
        AnimButtons& b = animButtons_[g];
        b.key->setEnabled(animation.enabled);
        b.prev->setEnabled(animation.enabled && state.hasPrev);
        b.next->setEnabled(animation.enabled && state.hasNext);
        b.key->setText(state.keyAtCursor ? QStringLiteral("◆") : QStringLiteral("◇"));
        b.key->setStyleSheet(state.animated ? QStringLiteral("QToolButton { color: %1; }")
                                                    .arg(animGroupColor(static_cast<core::AnimGroup>(g)).name())
                                            : QString());
        b.key->setToolTip(state.keyAtCursor ? QStringLiteral("Toglie il fotogramma chiave sul cursore")
                          : state.animated  ? QStringLiteral("Mette un fotogramma chiave sul cursore (col valore di adesso)")
                                            : QStringLiteral("Anima: mette un fotogramma chiave sul cursore"));
    }
    countNote_->setText(count > 1 ? QStringLiteral("%1 pezzi scelti: ogni modifica vale per tutti (si vedono i valori del primo).").arg(count)
                                  : QString());
    countNote_->setVisible(count > 1);
    updating_ = false;
}

}  // namespace editor::app
