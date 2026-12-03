#include "EditorApp/ScopePanel.h"
#include "EditorApp/ScopeRender.h"
#include "EditorApp/UiText.h"
#include "EditorCore/ColorCorrection.h"

#include <QtCore/QTimer>
#include <QtGui/QPainter>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QVBoxLayout>

namespace editor::app {

namespace {
constexpr int kScopeWidth = 480;     // il fotogramma si riduce a questa larghezza prima di misurarlo
constexpr int kScopeHeight = 130;    // altezza dell'area di ogni scope
constexpr int kRefreshMs = 66;       // circa 15 aggiornamenti al secondo
}  // namespace

// L'area nera di uno scope: mostra l'immagine disegnata da renderScope (rifatta se cambia la misura del widget o i dati).
class ScopeCanvas : public QWidget
{
public:
    explicit ScopeCanvas(QWidget* parent = nullptr) : QWidget(parent)
    {
        setFixedHeight(kScopeHeight);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    void setScope(const core::ScopeData& data, core::ScopeKind kind)
    {
        data_ = &data;
        kind_ = kind;
        dirty_ = true;
        update();
    }
    QImage image() const
    {
        redraw();
        return image_;
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        redraw();
        QPainter p(this);
        p.drawImage(0, 0, image_);
        if (data_ == nullptr || data_->width == 0) {
            p.setPen(QColor(150, 150, 150));
            p.drawText(rect(), Qt::AlignCenter, QStringLiteral("Nessun pezzo da misurare"));
        }
    }
    void resizeEvent(QResizeEvent*) override { dirty_ = true; }

private:
    void redraw() const
    {
        if (!dirty_ && image_.size() == size())
            return;
        const core::ScopeData empty;
        image_ = renderScope(data_ != nullptr ? *data_ : empty, kind_, size());
        dirty_ = false;
    }
    const core::ScopeData* data_ = nullptr;
    core::ScopeKind kind_ = core::ScopeKind::Histogram;
    mutable QImage image_;
    mutable bool dirty_ = true;
};

ScopePanel::ScopePanel(QWidget* parent, bool remember) : QWidget(parent), remember_(remember)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    static const core::ScopeKind defaults[2] = {core::ScopeKind::Histogram, core::ScopeKind::Vectorscope};
    for (int i = 0; i < 2; ++i) {
        combo_[i] = new QComboBox;
        combo_[i]->setObjectName(QStringLiteral("scopeScelta%1").arg(i + 1));
        for (core::ScopeKind k : {core::ScopeKind::Waveform, core::ScopeKind::Parade, core::ScopeKind::Vectorscope, core::ScopeKind::Histogram})
            combo_[i]->addItem(scopeKindName(k), static_cast<int>(k));
        combo_[i]->setToolTip(QStringLiteral("Che scope mostrare"));
        canvas_[i] = new ScopeCanvas;
        canvas_[i]->setObjectName(QStringLiteral("scopeArea%1").arg(i + 1));
        layout->addWidget(combo_[i]);
        layout->addWidget(canvas_[i]);
        connect(combo_[i], &QComboBox::currentIndexChanged, this, [this, i](int) {
            canvas_[i]->setScope(data_, kind(i));
            if (remember_)
                settings().setValue(QStringLiteral("scope/scelta%1").arg(i + 1), static_cast<int>(kind(i)));
        });
    }
    core::ScopeKind chosen[2] = {defaults[0], defaults[1]};
    if (remember_) {
        // La scelta fatta l'ultima volta (valori non validi: quelli di partenza).
        for (int i = 0; i < 2; ++i) {
            const int saved = settings().value(QStringLiteral("scope/scelta%1").arg(i + 1), -1).toInt();
            if (combo_[i]->findData(saved) >= 0)
                chosen[i] = static_cast<core::ScopeKind>(saved);
        }
    }
    setKinds(chosen[0], chosen[1]);
    timer_ = new QTimer(this);
    timer_->setInterval(kRefreshMs);
    connect(timer_, &QTimer::timeout, this, [this] { refresh(); });
}

ScopePanel::~ScopePanel() = default;

QSize ScopePanel::sizeHint() const
{
    return QSize(240, 2 * (kScopeHeight + 22) + 2);
}

void ScopePanel::setKinds(core::ScopeKind first, core::ScopeKind second)
{
    const core::ScopeKind kinds[2] = {first, second};
    for (int i = 0; i < 2; ++i) {
        const int at = combo_[i]->findData(static_cast<int>(kinds[i]));
        if (at >= 0)
            combo_[i]->setCurrentIndex(at);  // (ridisegna dal segnale)
        canvas_[i]->setScope(data_, kinds[i]);
    }
}

core::ScopeKind ScopePanel::kind(int index) const
{
    return static_cast<core::ScopeKind>(combo_[index]->currentData().toInt());
}

QImage ScopePanel::rendered(int index) const
{
    return canvas_[index]->image();
}

void ScopePanel::setGpu(bool enabled, bool allowSoftware)
{
    gpuEnabled_ = enabled;
    gpuAllowSoftware_ = allowSoftware;
    gpuTried_ = false;  // si riprova alla prossima misura
    gpuScopes_.reset();
    gpuDevice_.reset();
    hasLast_ = false;  // e si rimisura (anche se il fotogramma è lo stesso)
}

void ScopePanel::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    refresh(true);
    timer_->start();
}

void ScopePanel::hideEvent(QHideEvent* event)
{
    QWidget::hideEvent(event);
    timer_->stop();
}

void ScopePanel::refresh(bool force)
{
    std::optional<Source> src;
    if (source)
        src = source();
    const bool has = src && src->frame && src->frame->width > 0 && src->frame->height > 0 && !src->frame->pixels.empty();
    if (!has) {
        if (data_.width == 0 && !force && !hasLast_)
            return;
        data_ = core::ScopeData{};
        lastFrame_.reset();
        hasLast_ = false;
        for (int i = 0; i < 2; ++i)
            canvas_[i]->setScope(data_, kind(i));
        return;
    }
    if (!force && hasLast_ && lastFrame_ == src->frame && lastTransform_ == src->transform)
        return;
    lastFrame_ = src->frame;
    lastTransform_ = src->transform;
    hasLast_ = true;

    // Il fotogramma ridotto è una copia nostra: la correzione colore si applica a lei, non al fotogramma condiviso col monitor.
    std::vector<std::uint8_t> small;
    int w = 0, h = 0;
    core::scopeDownscale(src->frame->pixels.data(), src->frame->stride, src->frame->width, src->frame->height, kScopeWidth, small, w, h);
    if (w == 0)
        return;
    if (src->transform.hasColorCorrection())
        core::applyColorCorrection(small.data(), w * 4, w, h, core::PixelOrder::Bgra, src->transform);
    const bool bt709 = src->frame->height > 576;  // HD: BT.709, SD: BT.601
    lastMeasureOnGpu_ = false;
    if (gpuEnabled_ && !gpuTried_) {
        // Alla prima misura si prova a creare la GPU: senza scheda utilizzabile (o senza shader) si resta in CPU per sempre.
        gpuTried_ = true;
        gpuDevice_ = core::GpuDevice::create(gpuAllowSoftware_);
        if (gpuDevice_)
            gpuScopes_ = core::GpuScopes::create(*gpuDevice_);
        if (!gpuScopes_)
            gpuDevice_.reset();
    }
    if (gpuScopes_) {
        if (gpuScopes_->compute(small.data(), w * 4, w, h, bt709, data_)) {
            lastMeasureOnGpu_ = true;
        } else {
            // La GPU ha dato un errore: da ora in CPU.
            gpuScopes_.reset();
            gpuDevice_.reset();
        }
    }
    if (!lastMeasureOnGpu_)
        data_ = core::computeScopes(small.data(), w * 4, w, h, core::PixelOrder::Bgra, bt709);
    ++measures_;
    for (int i = 0; i < 2; ++i)
        canvas_[i]->setScope(data_, kind(i));
}

}  // namespace editor::app
