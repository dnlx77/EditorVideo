#include "EditorApp/PlayerWidget.h"

#include "EditorApp/TimelineWidget.h"
#include "EditorApp/TransportBar.h"
#include "EditorApp/UiText.h"
#include "EditorCore/AudioDecoder.h"
#include "EditorCore/ColorCorrection.h"
#include "EditorCore/MediaProbe.h"
#include "EditorCore/Playback.h"
#include "EditorCore/StillImage.h"
#include "EditorCore/VideoDecoder.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QTimer>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QTransform>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QStyle>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <limits>
#include <cmath>
#include <functional>
#include <optional>

namespace editor::app {

namespace {

constexpr std::size_t kMaxQueuedFrames = 8;
// Lunghezza della linea del tempo della Sorgente per un'immagine, in secondi.
constexpr double kStillSourceView = 10.0;
// All'indietro si decodifica in avanti un blocco alla volta, poi lo si mostra al contrario: al massimo questi
// fotogrammi (sono immagini grandi) o questi secondi per blocco.
constexpr std::size_t kReverseBlockFrames = 24;
constexpr double kReverseBlockSeconds = 1.0;

}  // namespace

// Area nera in cui viene disegnato il fotogramma corrente, con le proporzioni giuste.
class VideoView : public QWidget
{
public:
    explicit VideoView(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setMinimumSize(64, 36);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setAttribute(Qt::WA_OpaquePaintEvent);
    }

    void setFrame(std::shared_ptr<core::VideoFrame> frame)
    {
        frame_ = std::move(frame);
        if (frame_)
            message_.clear();
        update();
    }

    void setMessage(const QString& message)
    {
        frame_.reset();
        message_ = message;
        update();
    }

    void setBlank(bool blank)
    {
        if (blank != blank_) {
            blank_ = blank;
            update();
        }
    }

    // Vedi PlayerWidget::setShowStats.
    void setShowStats(bool on)
    {
        showStats_ = on;
        paintAvgMs_ = paintMaxMs_ = 0.0;
        paintSamples_ = 0;
        update();
    }
    // Chi calcola i tempi di decodifica e i fotogrammi saltati (il thread del video) li dà qui, per scriverli sull'immagine.
    std::function<QString()> statsText;
    std::function<QString()> extraStatsText;  // una seconda riga (es. la transizione), se non è vuota

    // Vedi PlayerWidget::setTransformCanvas.
    void setForceCanvas(bool force)
    {
        if (force == forceCanvas_)
            return;
        forceCanvas_ = force;
        transformed_ = false;  // la prossima setFrameTransform ricalcola come disegnare
        transform_ = core::Transform{};
        projectSize_ = QSize();
        update();
    }
    QRectF imageRect() const { return imageRect_; }
    QSize frameSize() const { return frame_ ? QSize(frame_->width, frame_->height) : QSize(); }
    std::shared_ptr<core::VideoFrame> frame() const { return frame_; }

    core::Transform drawnTransform() const { return transformed_ ? transform_ : core::Transform{}; }

    // Vedi PlayerWidget::setFrameTransform.
    void setFrameTransform(const core::Transform& transform, QSize projectSize)
    {
        const bool use = (!transform.isIdentity() || forceCanvas_) && projectSize.width() > 0 && projectSize.height() > 0;
        if (use == transformed_ && (!use || (transform == transform_ && projectSize == projectSize_)))
            return;
        transformed_ = use;
        transform_ = transform;
        projectSize_ = projectSize;
        update();
    }
    // Disegna il fotogramma trasformato dentro il fotogramma del progetto; restituisce quest'ultimo.
    QRectF canvasFor(QSize project) const
    {
        const QSizeF fitted = QSizeF(project).scaled(QSizeF(size()), Qt::KeepAspectRatio);
        return QRectF(QPointF((width() - fitted.width()) / 2, (height() - fitted.height()) / 2), fitted);
    }

    QRectF paintTransformed(QPainter& painter) const
    {
        const QRectF canvas = canvasFor(projectSize_);
        painter.save();
        painter.fillRect(canvas, Qt::black);
        painter.restore();
        drawInCanvas(painter, canvas, *frame_, transform_, projectSize_);
        return canvas;
    }

    // I pezzi dei livelli sopra V1, dal più basso al più alto, nel fotogramma del progetto, e fra l'uno e l'altro le scritte
    // del loro piano (senza livelli: tutte le scritte).
    void paintLayers(QPainter& painter, const QRectF& canvas) const
    {
        int level = 0;
        if (hasLayers()) {
            for (const PlayerWidget::LayerFrame& layer : layers_) {
                if (textPainter_)
                    textPainter_(painter, canvas, level, layer.level);
                level = std::max(level, layer.level);
                if (layer.frame)
                    drawInCanvas(painter, canvas, *layer.frame, layer.transform, layerProjectSize_);
            }
        }
        if (textPainter_)
            textPainter_(painter, canvas, level, std::numeric_limits<int>::max());
    }

    // Disegna un fotogramma con la sua trasformazione dentro `canvas` (il fotogramma del progetto, di misura `project`).
    static void drawInCanvas(QPainter& painter, const QRectF& canvas, const core::VideoFrame& frame, const core::Transform& transform,
                             QSize projectSize)
    {
        painter.save();
        painter.setClipRect(canvas);
        const core::TransformGeometry g = core::computeGeometry(transform, frame.width, frame.height, projectSize.width(),
                                                                projectSize.height());
        const QTransform toProject(g.toProject.a, g.toProject.b, g.toProject.c, g.toProject.d, g.toProject.tx, g.toProject.ty);
        QTransform toCanvas;
        toCanvas.translate(canvas.left(), canvas.top());
        toCanvas.scale(canvas.width() / projectSize.width(), canvas.height() / projectSize.height());
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setTransform(toProject * toCanvas, true);  // sopra il resto: l'origine è quella del fotogramma del file
        QPainterPath visible;
        visible.addRect(QRectF(QPointF(g.sourceLeft, g.sourceTop), QPointF(g.sourceRight, g.sourceBottom)));
        painter.setClipPath(visible, Qt::IntersectClip);
        painter.setOpacity(g.opacity);
        QImage image(frame.pixels.data(), frame.width, frame.height, frame.stride, QImage::Format_RGB32);
        if (transform.hasColorCorrection()) {
            // Correzione colore su una copia (il fotogramma originale è condiviso con la cache e con gli altri monitor).
            image = image.copy();
            core::applyColorCorrection(image.bits(), static_cast<int>(image.bytesPerLine()), image.width(), image.height(),
                                       core::PixelOrder::Bgra, transform);
        }
        painter.drawImage(QRectF(0, 0, frame.width, frame.height), image);
        painter.restore();
    }

    // Vedi PlayerWidget::setLayers.
    void setLayers(std::vector<PlayerWidget::LayerFrame> layers, QSize projectSize)
    {
        bool same = projectSize == layerProjectSize_ && layers.size() == layers_.size();
        for (std::size_t i = 0; same && i < layers.size(); ++i)
            same = layers[i].frame == layers_[i].frame && layers[i].transform == layers_[i].transform && layers[i].level == layers_[i].level;
        if (same)
            return;
        layers_ = std::move(layers);
        layerProjectSize_ = projectSize;
        update();
    }
    bool hasLayers() const { return !layers_.empty() && layerProjectSize_.width() > 0 && layerProjectSize_.height() > 0; }

    // Dimensione dell'area in pixel fisici (con lo zoom di Windows applicato).
    QSize pixelSize() const { return (QSizeF(size()) * devicePixelRatioF()).toSize(); }

    // Disegna qualcosa sopra l'immagine (le scritte): riceve il rettangolo dove sta il fotogramma. Nello spazio vuoto
    // (nero) il rettangolo ha le proporzioni di `blankSize`.
    void setTextPainter(std::function<void(QPainter&, const QRectF&, int, int)> paint)
    {
        textPainter_ = std::move(paint);
        update();
    }
    void setOverlay(std::function<void(QPainter&, const QRectF&)> overlay, QSize blankSize)
    {
        overlay_ = std::move(overlay);
        blankSize_ = blankSize;
        update();
    }

    // Mouse sull'immagine, in frazioni del rettangolo del fotogramma (0..1): premere restituisce true se si afferra
    // qualcosa (le scritte); allora spostamenti e rilascio arrivano a chi l'ha afferrato.
    std::function<bool(QPointF)> onImagePress;
    std::function<void(QPointF)> onImageMove;
    std::function<void(QPointF)> onImageRelease;

    std::function<void()> onResized;
    std::function<void()> onDoubleClicked;

protected:
    QPointF fractionOf(const QPoint& pos) const
    {
        if (imageRect_.isEmpty())
            return {-1.0, -1.0};
        return {(pos.x() - imageRect_.left()) / imageRect_.width(), (pos.y() - imageRect_.top()) / imageRect_.height()};
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        // (anche appena fuori dall'immagine: la maniglia di rotazione dei manipolatori sta fuori dal riquadro)
        if (event->button() == Qt::LeftButton && onImagePress && !imageRect_.isEmpty()
            && onImagePress(fractionOf(event->position().toPoint()))) {
            grabbing_ = true;
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (grabbing_ && onImageMove)
            onImageMove(fractionOf(event->position().toPoint()));
        else
            QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (grabbing_) {
            grabbing_ = false;
            if (onImageRelease)
                onImageRelease(fractionOf(event->position().toPoint()));
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && onDoubleClicked)
            onDoubleClicked();
    }

    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        if (onResized)
            onResized();
    }

    void paintEvent(QPaintEvent*) override
    {
        QElapsedTimer paintTimer;
        if (showStats_)
            paintTimer.start();
        QPainter painter(this);
        // Dichiarata dopo il painter: si distrugge prima, quindi può ancora disegnare. Misura il disegno e lo scrive sull'immagine.
        struct StatsGuard
        {
            VideoView& view;
            QPainter& painter;
            const QElapsedTimer& timer;
            ~StatsGuard()
            {
                if (!view.showStats_)
                    return;
                const double ms = timer.nsecsElapsed() / 1e6;
                view.paintAvgMs_ = view.paintSamples_ == 0 ? ms : view.paintAvgMs_ * 0.9 + ms * 0.1;
                if (view.paintSamples_ % 120 == 0)
                    view.paintMaxMs_ = ms;
                view.paintMaxMs_ = std::max(view.paintMaxMs_, ms);
                ++view.paintSamples_;
                const QString text = QStringLiteral("disegno %1 ms (max %2)%3")
                                         .arg(view.paintAvgMs_, 0, 'f', 1)
                                         .arg(view.paintMaxMs_, 0, 'f', 1)
                                         .arg(view.statsText ? QStringLiteral("  |  ") + view.statsText() : QString());
                painter.setRenderHint(QPainter::Antialiasing, false);
                painter.setOpacity(1.0);
                const QString extra = view.extraStatsText ? view.extraStatsText() : QString();
                const QString lines = extra.isEmpty() ? text : text + QLatin1Char('\n') + extra;
                const QRect box = painter.fontMetrics()
                                      .boundingRect(QRect(0, 0, 4000, 400), Qt::AlignLeft, lines)
                                      .adjusted(-6, -3, 6, 3)
                                      .translated(8, 8);
                painter.fillRect(box, QColor(0, 0, 0, 170));
                painter.setPen(QColor(255, 235, 120));
                painter.drawText(box, Qt::AlignCenter, lines);
            }
        } statsGuard{*this, painter, paintTimer};
        painter.fillRect(rect(), Qt::black);
        imageRect_ = QRectF();
        if (blank_) {
            if ((overlay_ || textPainter_ || hasLayers()) && blankSize_.width() > 0 && blankSize_.height() > 0) {
                imageRect_ = canvasFor(blankSize_);
                paintLayers(painter, imageRect_);
                if (overlay_)
                    overlay_(painter, imageRect_);
            }
            return;
        }
        if (frame_ && transformed_) {
            const QRectF canvas = paintTransformed(painter);
            imageRect_ = canvas;
            paintLayers(painter, canvas);
            if (overlay_)
                overlay_(painter, canvas);
        } else if (frame_ && hasLayers()) {
            // Un fotogramma già fatto (la transizione) con dei livelli sopra: sta nel fotogramma del progetto.
            const QRectF canvas = canvasFor(layerProjectSize_);
            const QImage image(frame_->pixels.data(), frame_->width, frame_->height, frame_->stride, QImage::Format_RGB32);
            painter.drawImage(canvas, image);
            imageRect_ = canvas;
            paintLayers(painter, canvas);
            if (overlay_)
                overlay_(painter, canvas);
        } else if (frame_) {
            // Di solito il decoder produce già fotogrammi della misura giusta e il disegno è 1:1, senza scalare.
            // Subito dopo un ridimensionamento della finestra può arrivare ancora qualche fotogramma della misura
            // precedente: lo adattiamo al volo.
            QImage image(frame_->pixels.data(), frame_->width, frame_->height, frame_->stride, QImage::Format_RGB32);
            const qreal dpr = devicePixelRatioF();
            image.setDevicePixelRatio(dpr);
            const QSizeF logical = QSizeF(frame_->width, frame_->height) / dpr;
            const QSizeF fitted = logical.scaled(QSizeF(size()), Qt::KeepAspectRatio);
            const bool exact = std::abs(fitted.width() - logical.width()) < 1.0
                            && std::abs(fitted.height() - logical.height()) < 1.0;
            const QSizeF drawn = exact ? logical : fitted;
            const QRectF target(QPointF((width() - drawn.width()) / 2, (height() - drawn.height()) / 2), drawn);
            painter.drawImage(target, image);
            imageRect_ = target;
            paintLayers(painter, target);
            if (overlay_)
                overlay_(painter, target);
        } else if (!message_.isEmpty()) {
            painter.setPen(QColor(200, 200, 200));
            painter.drawText(rect().adjusted(20, 20, -20, -20), Qt::AlignCenter | Qt::TextWordWrap, message_);
        }
    }

private:
    std::shared_ptr<core::VideoFrame> frame_;
    QString message_;
    bool blank_ = false;
    bool forceCanvas_ = false;  // si disegna sempre nel fotogramma del progetto, anche con la trasformazione di base
    bool transformed_ = false;  // si disegna con transform_ dentro il fotogramma del progetto (projectSize_)
    core::Transform transform_;
    QSize projectSize_;
    std::function<void(QPainter&, const QRectF&)> overlay_;
    std::function<void(QPainter&, const QRectF&, int, int)> textPainter_;
    std::vector<PlayerWidget::LayerFrame> layers_;
    QSize layerProjectSize_;
    QSize blankSize_;
    QRectF imageRect_;  // dove sta l'immagine, all'ultimo disegno
    bool grabbing_ = false;
    bool showStats_ = false;
    double paintAvgMs_ = 0.0;
    double paintMaxMs_ = 0.0;
    int paintSamples_ = 0;
};

PlayerWidget::PlayerWidget(QWidget* parent)
    : QWidget(parent)
{
    view_ = new VideoView;
    view_->statsText = [this] {
        return QStringLiteral("decodifica %1 ms (max %2)  |  fotogrammi saltati %3  |  coda %4")
            .arg(decodeAvgMs_.load(), 0, 'f', 1)
            .arg(decodeMaxMs_.load(), 0, 'f', 1)
            .arg(skippedFrames_.load())
            .arg(queuedFrameCount());
    };

    transport_ = new TransportBar(TransportBar::Kind::Source);
    transport_->onStart = [this] { seekTo(0.0); };
    transport_->onPreviousMark = [this] { stepToKeyframe(-1); };
    transport_->onPreviousFrame = [this] { stepFrame(-1); };
    transport_->onPlayPause = [this] { togglePlayPause(); };
    transport_->onStop = [this] { stop(); };
    transport_->onNextFrame = [this] { stepFrame(+1); };
    transport_->onNextMark = [this] { stepToKeyframe(+1); };
    transport_->onEnd = [this] { seekToEnd(); };
    transport_->onMarkIn = [this] { markIn(); };
    transport_->onMarkOut = [this] { markOut(); };
    transport_->onGoToIn = [this] { goToIn(); };
    transport_->onGoToOut = [this] { goToOut(); };
    transport_->onAdd = [this] {
        if (onAddRequested)
            onAddRequested();
    };
    transport_->onSpeedChosen = [this](double speed) { setBaseSpeed(speed); };
    transport_->onLoopToggled = [this](bool loop) { setLoop(loop); };
    transport_->onVolumeChanged = [this](int percent) { setVolume(percent); };
    transport_->onMuteToggled = [this](bool muted) { setMuted(muted); };
    transport_->onQualityChosen = [this](int divisor) {
        if (onPreviewQualityChosen)
            onPreviewQualityChosen(divisor);
    };

    timeline_ = new TimelineWidget;
    timeline_->onScrub = [this](double seconds) { updatePositionLabel(seconds); };
    timeline_->onSeek = [this](double seconds) { seekTo(seconds); };

    timeLabel_ = new QLabel;
    segmentLabel_ = new QLabel;
    // Le scritte non impongono una larghezza minima: in un pannello stretto si tagliano.
    timeLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    segmentLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    segmentLabel_->setTextFormat(Qt::RichText);
    // Sempre alta due righe (segmento + nota): così l'anteprima non cambia misura quando compare la nota.
    segmentLabel_->setMinimumHeight(fontMetrics().lineSpacing() * 2 + 4);
    decoderLabel_ = new QLabel;
    decoderLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    // Prima riga: i pulsanti, con il tempo in mezzo; sotto il segmento IN-OUT e il decoder.
    transport_->setInfoWidget(timeLabel_);
    controls_ = new QWidget;
    auto* controls = new QVBoxLayout(controls_);
    controls->setContentsMargins(0, 0, 0, 0);
    controls->setSpacing(0);
    controls->addWidget(transport_);
    auto* details = new QHBoxLayout;
    details->addWidget(segmentLabel_, 5);
    details->addWidget(decoderLabel_, 2);
    controls->addLayout(details);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    // La misura minima la decide minimumSizeHint (piccola), non la somma delle righe: quelle che non ci stanno si
    // nascondono (updateCompact).
    layout->setSizeConstraint(QLayout::SetNoConstraint);
    layout->addWidget(view_, 1);
    layout->addWidget(timeline_);
    layout->addWidget(controls_);

    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::PreciseTimer);
    timer_->setInterval(5);
    connect(timer_, &QTimer::timeout, this, [this] { tick(); });

    // Il decoder produce fotogrammi già della misura dell'anteprima. In pausa, a ridimensionamento finito,
    // ridecodifichiamo il fotogramma corrente alla nuova misura per averlo nitido.
    resizeRefresh_ = new QTimer(this);
    resizeRefresh_->setSingleShot(true);
    resizeRefresh_->setInterval(150);
    connect(resizeRefresh_, &QTimer::timeout, this, [this] {
        if (video_ && !playing_)
            showFrameAt(position_);
    });
    view_->onDoubleClicked = [this] {
        if (onVideoDoubleClicked)
            onVideoDoubleClicked();
    };
    view_->onResized = [this] {
        if (!video_)
            return;
        const QSize pixels = view_->pixelSize();
        video_->setOutputSize(pixels.width(), pixels.height());
        resizeRefresh_->start();
    };

    updateControls();
    updatePositionLabel(0.0);
}

// Quello che prepareFile() fa in un thread a parte: i decodificatori del file aperti e il video già posizionato.
struct PlayerWidget::Standby
{
    QString path;
    QString source;      // il file da cui leggere il video (path o il suo proxy) al momento della richiesta
    QString videoPath;   // quello che si è aperto davvero
    double start = 0.0;
    QSize box;
    std::unique_ptr<core::VideoDecoder> video;
    std::unique_ptr<core::AudioDecoder> audio;
    std::shared_ptr<core::VideoFrame> frame;  // il fotogramma di `start`
    std::atomic<bool> cancel{false};
    std::thread thread;

    ~Standby()
    {
        cancel = true;
        if (thread.joinable())
            thread.join();
    }
};

PlayerWidget::~PlayerWidget()
{
    stopWorkers();
    standby_.reset();
}

void PlayerWidget::prepareFile(const QString& path, double startSeconds)
{
    if (path.isEmpty())
        return;
    if (standby_ && standby_->path == path && std::abs(standby_->start - startSeconds) < 1e-6)
        return;
    const QString source = videoSourceFor ? videoSourceFor(path) : path;
    auto standby = std::make_unique<Standby>();
    Standby* work = standby.get();
    work->path = path;
    work->source = source;
    work->start = std::max(0.0, startSeconds);
    work->box = view_->pixelSize();
    standby_.reset();  // la preparazione di prima (se c'è) finisce o si interrompe
    work->thread = std::thread([work, source, path] {
        const std::string utf8Path = nativeUtf8(path);
        if (source != path) {
            try {
                work->video = std::make_unique<core::VideoDecoder>(nativeUtf8(source));
                work->videoPath = source;
            } catch (const std::exception&) {
                // Proxy non leggibile: si usa l'originale.
            }
        }
        if (!work->video && !work->cancel) {
            try {
                work->video = std::make_unique<core::VideoDecoder>(utf8Path);
                work->videoPath = path;
            } catch (const std::exception&) {
                // Senza video (o non apribile): ci penserà openFile come al solito.
            }
        }
        if (work->video && !work->cancel) {
            try {
                work->video->setOutputSize(work->box.width(), work->box.height());
                work->frame = work->video->seek(work->start);
            } catch (const std::exception&) {
                work->video.reset();  // decodifica che non riesce: openFile rifà tutto da solo
            }
        }
        if (!work->cancel) {
            try {
                work->audio = std::make_unique<core::AudioDecoder>(utf8Path);
            } catch (const std::exception&) {
                // File senza audio.
            }
        }
    });
    standby_ = std::move(standby);
}

bool PlayerWidget::hasMedia() const
{
    return video_ != nullptr || ownAudio_;
}

void PlayerWidget::openFile(const QString& path)
{
    // Preparato in anticipo (prepareFile)? Si usa se è lo stesso file, letto dalla stessa origine (proxy compreso).
    std::unique_ptr<Standby> prepared = std::move(standby_);
    if (prepared) {
        const QString source = videoSourceFor ? videoSourceFor(path) : path;
        if (prepared->path != path || prepared->source != source) {
            prepared.reset();
        } else {
            prepared->thread.join();  // di solito ha già finito
            if (!prepared->video || !prepared->frame)
                prepared.reset();
        }
    }
    closeFile();
    const std::string utf8Path = nativeUtf8(path);

    QString videoError;
    bool noVideoStream = false;  // un file solo audio: niente da segnalare
    videoPath_ = path;
    std::shared_ptr<core::VideoFrame> preparedFrame;
    if (prepared) {
        video_ = std::move(prepared->video);
        videoPath_ = prepared->videoPath;
        preparedFrame = std::move(prepared->frame);
        ++standbyAdopted_;
    } else if (const QString source = videoSourceFor ? videoSourceFor(path) : path; source != path) {
        try {
            video_ = std::make_unique<core::VideoDecoder>(nativeUtf8(source));
            videoPath_ = source;
        } catch (const std::exception&) {
            // Proxy non leggibile: si usa l'originale.
        }
    }
    try {
        if (!video_)
            video_ = std::make_unique<core::VideoDecoder>(utf8Path);
    } catch (const core::NoStreamError& e) {
        videoError = QString::fromUtf8(e.what());
        noVideoStream = true;
    } catch (const std::exception& e) {
        videoError = QString::fromUtf8(e.what());
    }
    path_ = path;
    std::unique_ptr<core::AudioDecoder> own;
    try {
        own = prepared && prepared->audio ? std::move(prepared->audio) : std::make_unique<core::AudioDecoder>(utf8Path);
        ownAudioDuration_ = std::max(0.0, own->durationSeconds());
        ownAudio_ = true;
    } catch (const std::exception&) {
        // File senza audio: si riproduce solo il video.
    }

    if (!hasMedia()) {
        path_.clear();
        view_->setMessage(QStringLiteral("Anteprima non disponibile.\n%1").arg(videoError));
        updateControls();
        return;
    }
    openAudio(std::move(own));  // nessun thread è ancora partito: il decoder passa al thread dell'audio solo con play()

    duration_ = std::max({0.0, video_ ? video_->durationSeconds() : 0.0, ownAudioDuration_});
    // Un'immagine nel monitor Sorgente si guarda su una linea del tempo corta (nel file può durare un'ora): IN e OUT dicono
    // quanto sarà lungo il pezzo, che poi si allunga nella timeline.
    if (core::isImagePath(utf8Path))
        duration_ = std::min(duration_, kStillSourceView);
    timeline_->setDuration(duration_);
    // Preparato in anticipo: si resta dove il decoder è già (il punto da cui il montaggio vuole partire), non si torna a 0.
    const double firstAt = preparedFrame ? prepared->start : 0.0;
    position_ = firstAt;
    displayedTime_ = firstAt;
    frameDuration_ = video_ && video_->frameRate() > 0 ? 1.0 / video_->frameRate() : 0.04;
    timeline_->setFrameDuration(frameDuration_);
    // Per un video i fotogrammi chiave arrivano dall'analisi del file (setKeyframes); senza video non servono.
    segment_.reset({}, duration_);
    ranges_.clear();
    updateSegmentUi();

    if (video_) {
        const QSize pixels = view_->pixelSize();
        video_->setOutputSize(pixels.width(), pixels.height());
        if (preparedFrame && prepared->box == pixels) {
            displayedTime_ = preparedFrame->time;
            view_->setFrame(std::move(preparedFrame));
            decoderAtDisplayed_ = true;
            refreshDecoderText();
        } else {
            showFrameAt(0.0);
        }
    } else if (!videoError.isEmpty() && !noVideoStream)
        view_->setMessage(QStringLiteral("Video non riproducibile, solo audio.\n%1").arg(videoError));
    else
        view_->setMessage(QStringLiteral("Solo audio"));

    updateControls();
    updatePositionLabel(firstAt);
}

void PlayerWidget::reloadVideo()
{
    if (path_.isEmpty() || !video_)
        return;
    const QString source = videoSourceFor ? videoSourceFor(path_) : path_;
    if (source == videoPath_)
        return;
    std::unique_ptr<core::VideoDecoder> decoder;
    try {
        decoder = std::make_unique<core::VideoDecoder>(nativeUtf8(source));
    } catch (const std::exception&) {
        return;  // non leggibile: si resta su quello aperto
    }
    // Stesso punto: in riproduzione si riparte da dove si è, in pausa si rimostra lo stesso fotogramma.
    const bool wasPlaying = playing_;
    const double at = wasPlaying ? currentPosition() : displayedTime_;
    if (wasPlaying)
        stopWorkers();
    video_ = std::move(decoder);
    videoPath_ = source;
    const QSize pixels = view_->pixelSize();
    video_->setOutputSize(pixels.width(), pixels.height());
    position_ = at;
    if (wasPlaying)
        startWorkers(at);
    else
        showFrameAt(at);
}

void PlayerWidget::setShowStats(bool on)
{
    view_->setShowStats(on);
}

void PlayerWidget::setExtraStats(std::function<QString()> text)
{
    view_->extraStatsText = std::move(text);
}

int PlayerWidget::queuedFrameCount()
{
    std::lock_guard lock(queueMutex_);
    return static_cast<int>(queue_.size());
}

void PlayerWidget::setPreviewQuality(int divisor)
{
    transport_->setQuality(divisor);
}

void PlayerWidget::openAudio(std::unique_ptr<core::AudioDecoder> own)
{
    audio_.reset();
    audioOut_.close();
    if (audioEnabled_)
        audioNote_.clear();
    if (!audioEnabled_ || path_.isEmpty() || !ownAudio_)
        return;
    try {
        if (own)
            audio_ = std::move(own);
        else
            audio_ = std::make_unique<core::AudioDecoder>(nativeUtf8(path_));
    } catch (const std::exception&) {
        audioNote_ = QStringLiteral("audio non leggibile");
        return;
    }
    // EDITORVIDEO_NO_AUDIO=1 simula un PC senza scheda audio (per provare quel caso anche dove la scheda c'è).
    const bool audioDisabled = qEnvironmentVariableIntValue("EDITORVIDEO_NO_AUDIO") != 0;
    if (audioDisabled || !audioOut_.open(audio_->sampleRate(), audio_->channels()))
        audioNote_ = QStringLiteral("audio non disponibile");
}

void PlayerWidget::setAudioEnabled(bool enabled)
{
    if (enabled == audioEnabled_)
        return;
    audioEnabled_ = enabled;
    if (!path_.isEmpty())
        openAudio();
}

void PlayerWidget::setExternalClock(std::function<std::optional<double>()> sequenceClock, double sequenceStart, double fileStart,
                                    double rate)
{
    externalClock_ = std::move(sequenceClock);
    externalSequenceStart_ = sequenceStart;
    externalFileStart_ = fileStart;
    clockRate_ = rate != 0.0 ? rate : 1.0;
}

void PlayerWidget::setAudioNote(const QString& note)
{
    if (audioNote_ == note)
        return;
    audioNote_ = note;
    updateControls();
}

void PlayerWidget::setBlank(bool blank)
{
    view_->setBlank(blank);
}

void PlayerWidget::setOverlay(std::function<void(QPainter&, const QRectF&)> overlay, QSize blankSize)
{
    view_->setOverlay(std::move(overlay), blankSize);
}

void PlayerWidget::setTextPainter(std::function<void(QPainter&, const QRectF&, int, int)> paint)
{
    view_->setTextPainter(std::move(paint));
}

void PlayerWidget::setFrameTransform(const core::Transform& transform, QSize projectSize)
{
    view_->setFrameTransform(transform, projectSize);
}

void PlayerWidget::setLayers(std::vector<LayerFrame> layers, QSize projectSize)
{
    view_->setLayers(std::move(layers), projectSize);
}

void PlayerWidget::showExternalFrame(std::shared_ptr<core::VideoFrame> frame)
{
    view_->setFrame(std::move(frame));
}

void PlayerWidget::setImageMouse(std::function<bool(QPointF)> press, std::function<void(QPointF)> move,
                                 std::function<void(QPointF)> release)
{
    view_->onImagePress = std::move(press);
    view_->onImageMove = std::move(move);
    view_->onImageRelease = std::move(release);
}

void PlayerWidget::setTransformCanvas(bool force)
{
    view_->setForceCanvas(force);
}

QRectF PlayerWidget::imageRect() const
{
    return view_->imageRect();
}

core::Transform PlayerWidget::drawnTransform() const
{
    return view_->drawnTransform();
}

QSize PlayerWidget::currentFrameSize() const
{
    return view_->frameSize();
}

std::shared_ptr<core::VideoFrame> PlayerWidget::currentFrame() const
{
    return view_->frame();
}

void PlayerWidget::updateOverlay()
{
    view_->update();
}

void PlayerWidget::closeFile()
{
    stopWorkers();
    playing_ = false;
    video_.reset();
    audio_.reset();
    audioOut_.close();
    path_.clear();
    videoPath_.clear();
    ownAudio_ = false;
    ownAudioDuration_ = 0.0;
    decoderText_.clear();
    duration_ = 0.0;
    position_ = 0.0;
    displayedTime_ = 0.0;
    timeline_->setDuration(0.0);
    timeline_->setKeyframes({});
    segment_.reset({}, 0.0);
    ranges_.clear();
    segmentNote_.clear();
    updateSegmentUi();
    view_->setMessage(idleMessage_);
    updateControls();
    updatePositionLabel(0.0);
}

void PlayerWidget::togglePlayPause()
{
    if (playing_) {
        pause();
        speed_ = baseSpeed_;  // finisce la spola
        updateControls();
    } else {
        play();
    }
}

void PlayerWidget::play()
{
    if (!hasMedia() || playing_)
        return;
    if (speed_ * (clockRate_ < 0 ? -1.0 : 1.0) < 0) {
        // Con una finestra (montaggio) ci pensa tick(): all'inizio del pezzo avvisa subito onWindowEnd.
        if (position_ <= 0.0005 && windowEnd_ <= 0) {
            speed_ = baseSpeed_;  // all'indietro dall'inizio: non c'è niente da riprodurre
            updateControls();
            return;
        }
    } else if (clockRate_ > 0 && duration_ > 0 && position_ >= duration_ - 0.05) {
        position_ = 0.0;  // alla fine: si ricomincia dall'inizio
    }
    playStart_ = position_;
    hasPlayStart_ = true;
    startWorkers(position_);
    playing_ = true;
    timeline_->resumeFollowing();  // la linea del tempo torna a seguire il cursore
    updateControls();
}

void PlayerWidget::pause()
{
    if (!playing_)
        return;
    position_ = std::clamp(clock(), 0.0, duration_ > 0 ? duration_ : clock());
    stopWorkers();
    playing_ = false;
    updateControls();
    updatePositionLabel(position_);
}

void PlayerWidget::stop()
{
    if (!hasMedia())
        return;
    if (playing_)
        pause();
    speed_ = baseSpeed_;
    if (hasPlayStart_)
        seekTo(playStart_);
    updateControls();
}

void PlayerWidget::setBaseSpeed(double speed)
{
    baseSpeed_ = speed > 0 ? speed : 1.0;
    setSpeed(baseSpeed_);
}

void PlayerWidget::setSpeed(double speed)
{
    if (speed == 0.0 || speed == speed_)
        return;
    speed_ = speed;
    if (playing_)
        restartAt(clock());
    updateControls();
}

void PlayerWidget::shuttle(int direction)
{
    if (!hasMedia())
        return;
    setSpeed(core::shuttleSpeed(speed_, playing_, direction));
    if (!playing_)
        play();
}

void PlayerWidget::setLoop(bool loop)
{
    loop_ = loop;
    updateControls();
}

void PlayerWidget::setVolume(int percent)
{
    volume_ = std::clamp(percent, 0, 100);
    if (volume_ > 0)
        muted_ = false;
    updateGain();
}

void PlayerWidget::setMuted(bool muted)
{
    muted_ = muted;
    updateGain();
}

void PlayerWidget::updateGain()
{
    // Al quadrato: il cursore segue meglio come si sente il volume.
    const float level = static_cast<float>(volume_) / 100.0f;
    gain_ = muted_ ? 0.0f : level * level;
    updateControls();
}

void PlayerWidget::restartAt(double position)
{
    stopWorkers();
    position_ = duration_ > 0 ? std::clamp(position, 0.0, duration_) : std::max(0.0, position);
    startWorkers(position_);
}

void PlayerWidget::seekTo(double seconds)
{
    if (!hasMedia())
        return;
    const double target = std::clamp(seconds, 0.0, duration_ > 0 ? duration_ : std::max(0.0, seconds));
    const bool wasPlaying = playing_;
    if (wasPlaying)
        stopWorkers();
    position_ = target;
    if (wasPlaying)
        startWorkers(target);
    else if (video_ && !alreadyShowing(target))
        showFrameAt(target);
    updateControls();
    updatePositionLabel(target);
}

void PlayerWidget::seekRelative(double deltaSeconds)
{
    seekTo(currentPosition() + deltaSeconds);
}

double PlayerWidget::currentPosition()
{
    return playing_ ? clock() : position_;
}

QString PlayerWidget::statusText() const
{
    return decoderLabel_->text();
}

void PlayerWidget::startWorkers(double from)
{
    // Il fotogramma di partenza si decodifica qui (a thread fermi), poi il thread video prosegue dal successivo.
    if (video_ && !alreadyShowing(from))
        showFrameAt(from);

    {
        std::lock_guard lock(queueMutex_);
        queue_.clear();
        videoEnded_ = video_ == nullptr;
    }

    // Un pezzo inverso (clockRate_ < 0) nel montaggio che va avanti si legge all'indietro nel file, e viceversa.
    workerSpeed_ = clockRate_ < 0 ? -speed_ : speed_;
    audioActive_ = audio_ != nullptr && audioOut_.isOpen() && core::audibleAtSpeed(speed_);
    audioEnded_ = !audioActive_;
    audioFrom_ = from;
    if (audioActive_) {
        audio_->seek(from);
        audioOut_.reset();
        audioStart_ = from;
    }
    audioClock_ = audioActive_;
    wallBase_ = from;
    wallStart_ = std::chrono::steady_clock::now();

    stopWorkers_ = false;
    if (video_)
        video_->setReadBackward(workerSpeed_ < 0);  // all'indietro anche la lettura anticipata va all'indietro
    decoderAtDisplayed_ = false;  // il thread video porta avanti il decoder
    if (video_ && workerSpeed_ < 0)
        videoThread_ = std::thread([this, from] { videoReverseWorker(from); });
    else if (video_)
        videoThread_ = std::thread([this] { videoWorker(); });
    if (audioActive_)
        audioThread_ = std::thread([this] { audioWorker(); });
    timer_->start();
}

void PlayerWidget::stopWorkers()
{
    timer_->stop();
    stopWorkers_ = true;
    queueSpace_.notify_all();
    if (videoThread_.joinable())
        videoThread_.join();
    if (audioThread_.joinable())
        audioThread_.join();
    audioOut_.reset();
    if (video_)
        video_->setReadBackward(false);

    std::lock_guard lock(queueMutex_);
    queue_.clear();
}

void PlayerWidget::videoWorker()
{
    try {
        while (!stopWorkers_) {
            {
                std::unique_lock lock(queueMutex_);
                queueSpace_.wait(lock, [this] { return stopWorkers_ || queue_.size() < kMaxQueuedFrames; });
                if (stopWorkers_)
                    break;
            }
            const auto decodeBegan = std::chrono::steady_clock::now();
            auto frame = video_->nextFrame();
            const double decodeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - decodeBegan).count();
            decodeAvgMs_ = decodeAvgMs_ * 0.9 + decodeMs * 0.1;
            decodeMaxMs_ = std::max(decodeMaxMs_.load() * 0.995, decodeMs);  // il massimo scende piano
            std::lock_guard lock(queueMutex_);
            if (!frame) {
                videoEnded_ = true;
                break;
            }
            queue_.push_back(std::move(frame));
        }
    } catch (const std::exception&) {
        // Errore di decodifica a metà file: il video si ferma sull'ultimo fotogramma, l'audio prosegue.
        std::lock_guard lock(queueMutex_);
        videoEnded_ = true;
    }
}

void PlayerWidget::videoReverseWorker(double from)
{
    // Il fotogramma `from` è già visibile: si parte da quello prima. Ogni blocco [inizio, fine) si decodifica in avanti
    // dal fotogramma chiave (seek), poi va nella coda dal più recente al più vecchio.
    double blockEnd = from - frameDuration_ / 2;
    try {
        while (!stopWorkers_ && blockEnd > 0.0) {
            const double length = std::min(kReverseBlockSeconds, kReverseBlockFrames * frameDuration_);
            const double blockStart = std::max(0.0, blockEnd - length);
            std::vector<std::shared_ptr<core::VideoFrame>> block;
            for (auto frame = video_->seek(blockStart); frame && frame->time < blockEnd && !stopWorkers_;
                 frame = video_->nextFrame()) {
                if (frame->time >= blockStart - frameDuration_ / 2)
                    block.push_back(std::move(frame));
            }
            if (stopWorkers_)
                break;
            // Il blocco dopo finisce dove inizia questo (prima di cedere i fotogrammi alla coda).
            const double earliest = block.empty() ? blockStart : std::min(blockStart, block.front()->time);
            for (auto it = block.rbegin(); it != block.rend(); ++it) {
                std::unique_lock lock(queueMutex_);
                queueSpace_.wait(lock, [this] { return stopWorkers_ || queue_.size() < kMaxQueuedFrames; });
                if (stopWorkers_)
                    break;
                queue_.push_back(std::move(*it));
            }
            blockEnd = earliest;
            if (blockStart <= 0.0)
                break;
        }
    } catch (const std::exception&) {
        // Errore di decodifica: ci si ferma sull'ultimo fotogramma mostrato.
    }
    std::lock_guard lock(queueMutex_);
    videoEnded_ = true;
}

void PlayerWidget::audioWorker()
{
    try {
        bool first = true;
        const int channels = audio_->channels();
        const double rate = audio_->sampleRate();
        const double speed = workerSpeed_;
        // A velocità diverse da 1x i campioni passano dal TimeStretch (stessa intonazione), con il volume dell'anteprima.
        core::AudioRatePipe pipe(channels, static_cast<int>(rate), speed);
        const core::AudioRatePipe::Write write = [this](const std::int16_t* samples, std::size_t count) {
            return audioOut_.write(samples, count, stopWorkers_);
        };
        while (!stopWorkers_) {
            auto chunk = audio_->next();
            if (!chunk)
                break;
            const double time = chunk->time;
            if (first) {
                first = false;
                audioStart_ = time;
                // L'audio può cominciare più avanti di `from`: fino a lì silenzio, così l'orologio parte dal punto giusto.
                const double gap = std::round((time - audioFrom_) * rate / speed);
                if (gap > 0 && gap < rate * 3600) {
                    audioStart_ = audioFrom_;
                    if (!core::writeSilence(static_cast<std::size_t>(gap), channels, static_cast<int>(rate), write))
                        break;
                }
            }
            if (!pipe.process(chunk->samples.data(), chunk->samples.size(), gain_, write))
                break;
        }
        if (!stopWorkers_) {
            pipe.finish(gain_, write);
            audioOut_.flush();
        }
    } catch (const std::exception&) {
        // Errore di decodifica: l'orologio passa al tempo reale e il video prosegue.
    }
    audioEnded_ = true;
}

double PlayerWidget::clock()
{
    if (externalClock_) {
        if (const std::optional<double> sequenceTime = externalClock_())
            return externalFileStart_ + (*sequenceTime - externalSequenceStart_) * clockRate_;
    }
    if (audioClock_) {
        const double now =
            audioStart_.load() + audioOut_.playedFrames() / double(audioOut_.sampleRate()) * workerSpeed_;
        if (audioEnded_ && audioOut_.drained()) {
            // Audio finito (o più corto del video): da qui in poi si va avanti con il tempo reale.
            audioClock_ = false;
            wallBase_ = now;
            wallStart_ = std::chrono::steady_clock::now();
        }
        return now;
    }
    return wallBase_
         + workerSpeed_ * std::abs(clockRate_) * std::chrono::duration<double>(std::chrono::steady_clock::now() - wallStart_).count();
}

void PlayerWidget::tick()
{
    const double now = clock();
    const bool reverse = workerSpeed_ < 0;

    std::shared_ptr<core::VideoFrame> latest;
    bool videoDone = false;
    {
        std::lock_guard lock(queueMutex_);
        // Mostriamo l'ultimo fotogramma il cui tempo è già arrivato; quelli in ritardo vengono saltati. All'indietro
        // la coda va dal più recente al più vecchio, e "arrivato" vuol dire non prima di adesso.
        while (!queue_.empty()) {
            const double t = queue_.front()->time;
            const bool due = reverse ? t >= now : t <= now;
            const bool inWindow = windowEnd_ <= 0 || (reverse ? t >= windowStart_ - 0.001 : t < windowEnd_ - 0.001);
            if (!due || !inWindow)
                break;
            if (latest)
                ++skippedFrames_;  // c'era già un fotogramma da mostrare: questo è arrivato in ritardo e quello prima si salta
            latest = std::move(queue_.front());
            queue_.pop_front();
        }
        videoDone = videoEnded_ && queue_.empty();
    }
    queueSpace_.notify_one();
    if (latest) {
        displayedTime_ = latest->time;
        view_->setFrame(std::move(latest));
    }

    position_ = duration_ > 0 ? std::clamp(now, 0.0, duration_) : std::max(0.0, now);
    // Il cursore segue ogni passo; il testo del tempo basta aggiornarlo ~30 volte al secondo (alla fine e in pausa
    // lo aggiorna comunque updatePositionLabel).
    timeline_->setPlayhead(position_);
    if (video_) {
        const auto [from, to] = video_->cachedRange();
        timeline_->setCacheRange(from, to);
    }
    if (!labelClock_.isValid() || labelClock_.elapsed() >= 33) {
        updatePositionLabel(position_);
        labelClock_.restart();
    }

    if (windowEnd_ > 0 && !reverse && now >= windowEnd_ - 0.001) {
        // Fine del pezzo: ci si ferma qui e lo si dice a chi riproduce la sequenza.
        stopAt(windowEnd_, true);
        return;
    }
    if (windowEnd_ > 0 && reverse && now <= windowStart_ + 0.001) {
        stopAt(windowStart_, true);  // all'indietro: inizio del pezzo
        return;
    }

    // Ripetizione fra IN e OUT (o tutto il file): arrivati in fondo si riparte dall'altro capo.
    if (loop_ && windowEnd_ <= 0) {
        const bool segment = segment_.hasIn() || segment_.hasOut();
        const double loopStart = segment ? segment_.in() : 0.0;
        const double loopEnd = segment ? segment_.out() : duration_;
        if (loopEnd > loopStart + frameDuration_) {
            if (!reverse && now >= loopEnd - 0.001) {
                restartAt(loopStart);
                return;
            }
            if (reverse && now <= loopStart + 0.001) {
                restartAt(loopEnd - frameDuration_);
                return;
            }
        }
    }

    if (reverse) {
        // All'indietro ci si ferma all'inizio del file.
        if (now <= 0.0005) {
            stopAt(0.0, false);
            speed_ = baseSpeed_;
            updateControls();
        }
        return;
    }

    core::PlaybackState state;
    state.hasVideo = video_ != nullptr;
    state.videoFinished = videoDone;
    state.audioActive = audioActive_;
    state.audioFinished = audioEnded_ && audioOut_.drained();
    state.clock = now;
    state.duration = duration_;
    if (core::playbackFinished(state)) {
        if (loop_ && windowEnd_ <= 0 && duration_ > 0) {
            restartAt(segment_.hasIn() ? segment_.in() : 0.0);  // ripetizione: il file finisce prima di OUT
            return;
        }
        // Un pezzo che arriva fino alla fine del file finisce qui, non al limite della finestra.
        stopAt(duration_ > 0 ? duration_ : position_, windowEnd_ > 0);
    }
}

void PlayerWidget::stopAt(double position, bool signalWindowEnd)
{
    stopWorkers();
    playing_ = false;
    position_ = position;
    updateControls();
    updatePositionLabel(position_);
    // onWindowEnd si chiama dopo, fuori da tick().
    if (signalWindowEnd) {
        QTimer::singleShot(0, this, [this] {
            if (onWindowEnd)
                onWindowEnd();
        });
    }
}

void PlayerWidget::showDecodeError(const std::exception& e)
{
    view_->setMessage(QStringLiteral("Errore di decodifica del video.\n%1").arg(QString::fromUtf8(e.what())));
}

void PlayerWidget::showFrameAt(double seconds)
{
    try {
        if (auto frame = video_->seek(seconds)) {
            displayedTime_ = frame->time;
            view_->setFrame(std::move(frame));
        }
        decoderAtDisplayed_ = true;
    } catch (const std::exception& e) {
        showDecodeError(e);
    }
    refreshDecoderText();
}

bool PlayerWidget::alreadyShowing(double seconds) const
{
    return video_ && decoderAtDisplayed_ && std::abs(displayedTime_ - seconds) <= frameDuration_ * 0.5 + 1e-6;
}

void PlayerWidget::refreshDecoderText()
{
    // Qui i thread sono fermi: si può leggere in sicurezza quale decoder è in uso.
    decoderText_ = QStringLiteral("Decodifica: %1").arg(QString::fromStdString(video_->decoderDescription()));
    if (videoPath_ != path_) {
        // Il nome del proxy finisce con la qualità ("..._1-2.mp4"): si dice quale si sta usando.
        static const QRegularExpression quality(QStringLiteral("_(1-\\d+)\\.mp4$"));
        const QRegularExpressionMatch match = quality.match(videoPath_);
        decoderText_ += match.hasMatch() ? QStringLiteral(", dal proxy %1").arg(match.captured(1).replace(QLatin1Char('-'), QLatin1Char('/')))
                                         : QStringLiteral(", dal proxy");
    }
    updateControls();
}

void PlayerWidget::updateControls()
{
    const bool media = hasMedia();
    transport_->setMediaEnabled(media);
    timeline_->setEnabled(media && duration_ > 0);
    transport_->setPlaying(playing_);
    transport_->setSpeed(speed_);
    transport_->setLoop(loop_);
    transport_->setVolume(volume_, muted_);

    QString decoder;
    if (video_)
        decoder = decoderText_;  // aggiornato da showFrameAt()
    else if (ownAudio_)
        decoder = QStringLiteral("Solo audio");
    if (!audioNote_.isEmpty() && media)
        decoder += QStringLiteral("  ·  %1").arg(audioNote_);
    decoderLabel_->setText(media ? decoder : QString());
}

void PlayerWidget::updatePositionLabel(double seconds)
{
    timeLabel_->setText(QStringLiteral("%1 / %2").arg(timeText(seconds), timeText(duration_)));
    timeline_->setPlayhead(seconds);
    const auto [from, to] = cachedRange();
    timeline_->setCacheRange(from, to);
}

std::pair<double, double> PlayerWidget::cachedRange() const
{
    return video_ ? video_->cachedRange() : std::pair{0.0, 0.0};
}

void PlayerWidget::setKeyframes(const std::vector<double>& keyframes)
{
    if (!hasMedia())
        return;
    // Arrivano a file già aperto: IN e OUT eventualmente messi nel frattempo restano (non si agganciano più).
    segment_.setKeyframes(keyframes);
    timeline_->setKeyframes(keyframes);
    updateSegmentUi();
}

double PlayerWidget::markTime() const
{
    // Con il video si segna il fotogramma che si vede, altrimenti la posizione corrente.
    return video_ ? displayedTime_ : position_;
}

void PlayerWidget::markIn()
{
    if (!hasMedia())
        return;
    if (playing_)
        pause();
    const double in = segment_.setIn(markTime());
    segmentNote_.clear();
    noteIsOutError_ = false;
    // Fra due fotogrammi chiave (se già noti): si può, la parte fino al fotogramma chiave dopo si ricodificherà.
    if (std::abs(segment_.snapToKeyframe(in) - in) > 0.0005)
        segmentNote_ = QStringLiteral("IN fra due fotogrammi chiave: all'esportazione la parte da qui al fotogramma chiave "
                                      "dopo viene ricodificata (taglio preciso), il resto si copia.");
    updateSegmentUi();
}

void PlayerWidget::markOut()
{
    if (!hasMedia())
        return;
    if (playing_)
        pause();
    // OUT comprende il fotogramma visibile: il segmento finisce alla fine di quel fotogramma.
    const double wanted = video_ ? displayedTime_ + frameDuration_ : position_;
    if (segment_.setOut(wanted)) {
        // La spiegazione su IN resta visibile; si toglie solo un eventuale errore su OUT.
        if (noteIsOutError_)
            segmentNote_.clear();
        noteIsOutError_ = false;
    } else {
        segmentNote_ = QStringLiteral("OUT deve stare dopo IN (%1).").arg(timeText(segment_.in()));
        noteIsOutError_ = true;
    }
    updateSegmentUi();
}

void PlayerWidget::clearSegment()
{
    segment_.clearIn();
    segment_.clearOut();
    segmentNote_.clear();
    updateSegmentUi();
}

void PlayerWidget::goToIn()
{
    seekTo(segment_.in());
}

void PlayerWidget::goToOut()
{
    // L'ultimo fotogramma compreso nel segmento.
    seekTo(std::max(segment_.in(), segment_.out() - (video_ ? frameDuration_ : 0.0)));
}

void PlayerWidget::stepFrame(int direction)
{
    if (!hasMedia())
        return;
    if (playing_)
        pause();
    if (!video_) {
        // Solo audio: niente fotogrammi, ci si sposta di 1/25 di secondo.
        seekTo(position_ + direction * frameDuration_);
        return;
    }
    try {
        if (direction > 0) {
            // Il decoder deve stare subito dopo il fotogramma visibile: dopo una riproduzione non è così.
            if (!decoderAtDisplayed_)
                showFrameAt(displayedTime_);
            if (auto frame = video_->nextFrame()) {
                displayedTime_ = frame->time;
                view_->setFrame(std::move(frame));
            }
        } else {
            showFrameAt(std::max(0.0, displayedTime_ - frameDuration_));
        }
    } catch (const std::exception& e) {
        showDecodeError(e);
    }
    position_ = displayedTime_;
    updatePositionLabel(position_);
}

void PlayerWidget::stepToKeyframe(int direction)
{
    if (!hasMedia())
        return;
    const std::vector<double>& keyframes = segment_.keyframes();
    if (keyframes.empty())
        return;
    if (playing_)
        pause();
    const double at = markTime();
    double target = 0.0;
    if (direction > 0) {
        const auto next = std::upper_bound(keyframes.begin(), keyframes.end(), at + 0.001);
        if (next == keyframes.end())
            return;
        target = *next;
    } else {
        const auto next = std::lower_bound(keyframes.begin(), keyframes.end(), at - 0.001);
        if (next == keyframes.begin())
            return;
        target = *std::prev(next);
    }
    seekTo(target);
}

void PlayerWidget::seekToEnd()
{
    if (!hasMedia())
        return;
    if (playing_)
        pause();
    seekTo(std::max(0.0, duration_ - (video_ ? frameDuration_ : 0.0)));
}

void PlayerWidget::updateSegmentUi()
{
    timeline_->setSegment(segment_.in(), segment_.out(), segment_.hasIn(), segment_.hasOut());
    timeline_->setKeptRanges(ranges_);
    if (onSegmentChanged)
        onSegmentChanged();
    if (!hasMedia()) {
        segmentLabel_->clear();
        return;
    }
    const auto marker = [](bool set, double seconds, const char* color) {
        return set ? QStringLiteral("<span style='color:%1'><b>%2</b></span>").arg(QLatin1String(color), timeText(seconds))
                   : QStringLiteral("<i>%1</i>").arg(timeText(seconds));
    };
    QString text = QStringLiteral("IN %1 &nbsp; OUT %2 &nbsp; Segmento <b>%3</b>")
                       .arg(marker(segment_.hasIn(), segment_.in(), "#46be5a"),
                            marker(segment_.hasOut(), segment_.out(), "#e15046"), timeText(segment_.length()));
    if (!ranges_.empty()) {
        double used = 0.0;
        for (const core::TimeRange& r : ranges_)
            used += r.length();
        text += QStringLiteral(" &nbsp;·&nbsp; Di questo file nel montaggio: <b>%1</b> tratti, <b>%2</b>")
                    .arg(ranges_.size())
                    .arg(timeText(used));
    }
    if (!segmentNote_.isEmpty())
        text += QStringLiteral("<br><small>%1</small>").arg(segmentNote_.toHtmlEscaped());
    segmentLabel_->setText(text);
}

const core::CutSegment& PlayerWidget::segment() const
{
    return segment_;
}

void PlayerWidget::setPlaybackWindow(double start, double end)
{
    windowStart_ = start;
    windowEnd_ = end;
}

void PlayerWidget::setIdleMessage(const QString& message)
{
    idleMessage_ = message;
    if (!hasMedia())
        view_->setMessage(idleMessage_);
}

void PlayerWidget::setChromeVisible(bool visible)
{
    chromeVisible_ = visible;
    timeline_->setVisible(visible);
    controls_->setVisible(visible);
    updateCompact();
}

QSize PlayerWidget::minimumSizeHint() const
{
    return {120, chromeVisible_ ? 64 : 36};
}

void PlayerWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    updateCompact();
}

void PlayerWidget::updateCompact()
{
    if (!chromeVisible_)
        return;
    // Dal meno importante: decoder e segmento (righe di testo), poi la linea del tempo.
    const int h = height();
    segmentLabel_->setVisible(h >= 220);
    decoderLabel_->setVisible(h >= 220 && width() >= 420);
    timeline_->setVisible(h >= 140);
}

void PlayerWidget::setInOut(double in, double out)
{
    segment_.setIn(in);
    segment_.setOut(out);
    segmentNote_.clear();
    noteIsOutError_ = false;
    updateSegmentUi();
}

void PlayerWidget::showNote(const QString& note)
{
    segmentNote_ = note;
    noteIsOutError_ = false;
    updateSegmentUi();
}

void PlayerWidget::setRanges(std::vector<core::TimeRange> ranges)
{
    ranges_ = std::move(ranges);
    segmentNote_.clear();
    noteIsOutError_ = false;
    updateSegmentUi();
}

}  // namespace editor::app
