#pragma once

#include "EditorApp/AudioOutput.h"
#include "EditorCore/CutSegment.h"
#include "EditorCore/TimeUtil.h"
#include "EditorCore/Transform.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QPointF>
#include <QtCore/QRect>
#include <QtCore/QRectF>
#include <QtCore/QSize>
#include <QtWidgets/QWidget>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

class QLabel;
class QPainter;
class QTimer;

namespace editor::core {
class AudioDecoder;
class VideoDecoder;
struct VideoFrame;
}  // namespace editor::core

namespace editor::app {

class TimelineWidget;
class TransportBar;
class VideoView;

// Anteprima con riproduzione audio/video sincronizzata, linea del tempo con i fotogrammi chiave e segmento IN-OUT.
//
// Due thread di lavoro: uno decodifica il video in una piccola coda, l'altro decodifica l'audio e lo manda
// alla scheda audio. Un timer nel thread dell'interfaccia legge l'orologio (quanto audio è già stato suonato,
// oppure il tempo trascorso se il file non ha audio) e mostra il fotogramma giusto per quell'istante.
class PlayerWidget : public QWidget
{
public:
    explicit PlayerWidget(QWidget* parent = nullptr);
    ~PlayerWidget() override;

    void openFile(const QString& path);
    // Prepara in anticipo, in un thread a parte, l'apertura di un file (decodificatore video e audio) e il suo posizionamento
    // su `startSeconds`: il prossimo openFile(`path`) li usa invece di aprire tutto da capo, e il passaggio da un pezzo del
    // montaggio al successivo non si ferma ad aspettare il disco e la GPU. Una nuova chiamata sostituisce la preparazione
    // precedente; chiamarla di nuovo con lo stesso file e lo stesso punto non fa nulla.
    void prepareFile(const QString& path, double startSeconds);
    void closeFile();
    bool hasMedia() const;

    void togglePlayPause();  // mettendo in pausa la velocità torna quella scelta (finisce la spola)
    void play();
    void pause();
    // Ferma e torna dove era partita l'ultima riproduzione.
    void stop();

    // Velocità. setBaseSpeed: quella scelta dal menu (positiva), con cui parte la riproduzione. setSpeed: quella del
    // momento, anche negativa (all'indietro); se si sta riproducendo si continua da qui alla nuova velocità.
    // L'audio si sente solo fino a 2x in avanti (core::audibleAtSpeed), con la stessa intonazione.
    void setBaseSpeed(double speed);
    void setSpeed(double speed);
    double speed() const { return speed_; }
    // Spola (J = -1, L = +1, premuti più volte): vedi core::shuttleSpeed. Se si è fermi parte la riproduzione.
    void shuttle(int direction);
    // Ripetizione: arrivata a OUT (o alla fine del file) la riproduzione riparte da IN (o dall'inizio).
    void setLoop(bool loop);
    bool loop() const { return loop_; }
    // Volume dell'anteprima (0-100) e muto: solo l'ascolto, non il file esportato.
    void setVolume(int percent);
    void setMuted(bool muted);

    // Riproduce solo fra `start` ed `end` (secondi del file), poi si ferma e chiama onWindowEnd: serve all'anteprima
    // della sequenza, che passa al pezzo successivo (o al precedente, all'indietro). end <= 0 = nessun limite.
    void setPlaybackWindow(double start, double end);
    std::function<void()> onWindowEnd;
    // Pulsante "aggiungi al montaggio" della barra dei comandi.
    std::function<void()> onAddRequested;

    // Da dove leggere il video di un file (il suo proxy, se c'è); nessuna funzione = dal file stesso. L'audio viene
    // sempre dal file.
    std::function<QString(const QString& path)> videoSourceFor;
    // Il file da cui leggere il video può essere cambiato (proxy pronto, qualità cambiata): se è così si riapre il
    // video e si resta allo stesso punto, anche durante la riproduzione.
    void reloadVideo();
    // Menu "Qualità anteprima" della barra dei comandi: 1 = originale, 2, 4, 8 (frazione della risoluzione).
    void setPreviewQuality(int divisor);
    // Scrive sull'immagine quanto dura il disegno di ogni fotogramma e la decodifica, i fotogrammi saltati perché in ritardo e quanti
    // ne aspettano in coda: per capire se l'anteprima è lenta (e cosa la rallenta).
    void setShowStats(bool on);
    // Una seconda riga per i tempi (ProgramMonitor ci mette quelli della transizione); vuota = niente.
    void setExtraStats(std::function<QString()> text);
    std::function<void(int divisor)> onPreviewQualityChosen;

    // Solo nero al posto dell'immagine (uno spazio vuoto del montaggio), senza chiudere il file.
    void setBlank(bool blank);
    // Qualcosa da disegnare sopra l'immagine (le scritte del montaggio): riceve il rettangolo del fotogramma, o, nello
    // spazio vuoto, un rettangolo con le proporzioni di `blankSize`. updateOverlay() lo fa ridisegnare.
    void setOverlay(std::function<void(QPainter&, const QRectF&)> overlay, QSize blankSize);
    // Mostra un fotogramma fatto da altri (la transizione del montaggio) al posto di quello del file; a riproduzione
    // ferma. Il prossimo fotogramma decodificato lo sostituisce.
    void showExternalFrame(std::shared_ptr<core::VideoFrame> frame);
    // Trasformazione (scala, posizione, rotazione, ritaglio, specchio, opacità) con cui si disegna il fotogramma del file:
    // l'immagine va nel fotogramma del progetto (`projectSize`, che ha le sue proporzioni e il resto resta nero). Quella di
    // base (o una misura nulla) = disegno normale, adattato alla finestra. Vale solo per i fotogrammi del file, non per
    // quelli fatti da altri (showExternalFrame).
    void setFrameTransform(const core::Transform& transform, QSize projectSize);
    // I pezzi di video dei livelli sopra V1 (V2, V3...) che si vedono ora, dal più basso al più alto: si disegnano sopra il
    // video, ognuno con la sua trasformazione, dentro il fotogramma del progetto (`projectSize`). Vuoto = nessuno.
    struct LayerFrame
    {
        std::shared_ptr<core::VideoFrame> frame;
        core::Transform transform;
        int level = 1;  // il piano del livello (1 = V2...), per mettere le scritte in mezzo (vedi setTextPainter)
    };
    void setLayers(std::vector<LayerFrame> layers, QSize projectSize);
    // true: il fotogramma si disegna sempre dentro il fotogramma del progetto (con le sue proporzioni), anche senza
    // trasformazione: serve ai manipolatori, che stanno sul fotogramma del progetto. Poi si richiama setFrameTransform.
    void setTransformCanvas(bool force);
    // Dove sta il fotogramma del progetto (o l'immagine) nel lettore, in coordinate del lettore, com'era all'ultimo disegno.
    QRectF imageRect() const;
    // Misura del fotogramma decodificato mostrato (vuota se non c'è); conta solo la forma.
    QSize currentFrameSize() const;
    // Il fotogramma decodificato mostrato (condiviso, da non modificare), nullptr se non c'è.
    std::shared_ptr<core::VideoFrame> currentFrame() const;
    // La trasformazione con cui è disegnato il fotogramma di V1 (Transform{} se è disegnato senza): per le prove.
    core::Transform drawnTransform() const;
    void updateOverlay();
    // Chi disegna le scritte: `paint(painter, rettangolo, da, a)` disegna quelle dei piani da `da` (compreso) ad `a` (escluso). Il
    // lettore lo chiama fra un livello e l'altro, così una scritta sta sopra i livelli sotto di lei e sotto quelli sopra.
    void setTextPainter(std::function<void(QPainter&, const QRectF&, int, int)> paint);
    // Il mouse sull'immagine, in frazioni del fotogramma (0..1): `press` dice se si afferra qualcosa (allora arrivano
    // `move` e `release`).
    void setImageMouse(std::function<bool(QPointF)> press, std::function<void(QPointF)> move, std::function<void(QPointF)> release);

    // Nasconde la linea del tempo e i comandi (l'anteprima della sequenza ha i suoi).
    void setChromeVisible(bool visible);
    // Imposta IN e OUT (es. per riprendere un pezzo della sequenza) e una nota sotto la linea del tempo.
    void setInOut(double in, double out);
    void showNote(const QString& note);

    // Per l'anteprima del montaggio: l'audio lo suona il mixer della sequenza (SequenceAudio), non questo lettore.
    // setAudioEnabled(false): il lettore non apre né suona nessun audio. setExternalClock: l'orologio della
    // riproduzione è questo (secondi della sequenza, quindi dell'audio che si sente) portato nei secondi del file:
    // `fileStart` + (tempo - `sequenceStart`) * `rate`, con `rate` i secondi di file per secondo di montaggio (la
    // velocità del pezzo, 1 = normale; negativo = pezzo inverso, il file si legge all'indietro); nessuna funzione = l'orologio di prima (audio del file o tempo reale), che con
    // `rate` ≠ 1 va a quella velocità. Da chiamare a riproduzione ferma. La funzione può restituire std::nullopt (es. l'audio non sta suonando): allora
    // l'orologio è quello di sempre (tempo reale).
    void setAudioEnabled(bool enabled);
    void setExternalClock(std::function<std::optional<double>()> sequenceClock, double sequenceStart, double fileStart, double rate = 1.0);
    void setAudioNote(const QString& note);

    void seekTo(double seconds);
    void seekRelative(double deltaSeconds);

    bool isPlaying() const { return playing_; }
    // Tratto del video già in memoria (vedi core::VideoDecoder::cachedRange), nei tempi del file; {0, 0} se nessuno.
    std::pair<double, double> cachedRange() const;
    double currentPosition();  // secondi

    // Segmento da tenere. IN resta dove lo si mette (taglio preciso), anche prima che arrivino i fotogrammi chiave;
    // OUT comprende il fotogramma visibile. Si lavora sul fotogramma che si vede.
    void setKeyframes(const std::vector<double>& keyframes);  // dall'analisi del file
    void markIn();
    void markOut();
    void clearSegment();
    void goToIn();
    void goToOut();
    void stepFrame(int direction);  // +1 fotogramma successivo, -1 precedente (mette in pausa)
    void stepToKeyframe(int direction);  // fotogramma chiave successivo (+1) o precedente (-1)
    void seekToEnd();                    // ultimo fotogramma
    double frameDuration() const { return frameDuration_; }
    TimelineWidget* timeline() const { return timeline_; }  // per lo zoom (menu e prove)
    // Doppio clic sull'immagine (schermo intero).
    std::function<void()> onVideoDoubleClicked;
    // Cosa scrivere nell'anteprima quando non c'è nessun file.
    void setIdleMessage(const QString& message);

    // Può diventare molto piccola: quando lo spazio è poco nasconde prima le righe secondarie (segmento, decoder) e poi
    // la linea del tempo, lasciando l'immagine e i comandi di riproduzione.
    QSize minimumSizeHint() const override;

protected:
    void resizeEvent(QResizeEvent* event) override;

public:
    const core::CutSegment& segment() const;

    // Tratti del file che sono nel montaggio (bande verdi), in ordine e già uniti. Va chiamato dopo setKeyframes(),
    // che li toglie.
    void setRanges(std::vector<core::TimeRange> ranges);
    std::function<void()> onSegmentChanged;  // IN, OUT o elenco dei tratti cambiati (anche aprendo un altro file)

private:
    // L'audio da riprodurre: quello del file o quello esterno. `own` = decoder dell'audio del file già aperto (si usa
    // se non c'è un audio esterno, invece di riaprire il file).
    void openAudio(std::unique_ptr<core::AudioDecoder> own = nullptr);
    void updateCompact();  // cosa mostrare per la misura attuale
    void startWorkers(double from);
    void stopWorkers();
    void videoWorker();
    void videoReverseWorker(double from);  // all'indietro: blocchi decodificati in avanti e poi mostrati al contrario
    void audioWorker();
    void restartAt(double position);  // durante la riproduzione: riparte da `position` (salto, ripetizione, velocità)
    void updateGain();

    double clock();
    void tick();
    QElapsedTimer labelClock_;  // ultimo aggiornamento dell'etichetta del tempo durante la riproduzione
    // Ferma la riproduzione in `position`; con signalWindowEnd avvisa poi onWindowEnd (fine del pezzo).
    void stopAt(double position, bool signalWindowEnd);
    void showFrameAt(double seconds);
    // true se il fotogramma di `seconds` è già quello mostrato e il decoder gli sta subito dopo: non serve cercarlo di nuovo.
    bool alreadyShowing(double seconds) const;
    void refreshDecoderText();  // dopo un fotogramma mostrato: quale decodificatore (e proxy) lo ha fatto
    struct Standby;             // vedi prepareFile
    std::unique_ptr<Standby> standby_;
    int standbyAdopted_ = 0;    // quante volte openFile ha usato una preparazione (per le prove)
    void showDecodeError(const std::exception& e);
    void updateControls();
    void updatePositionLabel(double seconds);
    void updateSegmentUi();
    double markTime() const;

    VideoView* view_ = nullptr;
    TransportBar* transport_ = nullptr;
    TimelineWidget* timeline_ = nullptr;
    QLabel* timeLabel_ = nullptr;
    QLabel* segmentLabel_ = nullptr;
    QWidget* controls_ = nullptr;
    QLabel* decoderLabel_ = nullptr;
    QTimer* timer_ = nullptr;
    QTimer* resizeRefresh_ = nullptr;

    std::unique_ptr<core::VideoDecoder> video_;
    std::unique_ptr<core::AudioDecoder> audio_;
    AudioOutput audioOut_;
    QString path_;                   // file aperto
    QString videoPath_;              // file da cui si legge il video: path_ o il suo proxy
    double ownAudioDuration_ = 0.0;  // durata dell'audio del file
    bool ownAudio_ = false;          // il file ha un audio
    bool audioEnabled_ = true;                 // vedi setAudioEnabled()
    std::function<std::optional<double>()> externalClock_;  // vedi setExternalClock()
    double externalSequenceStart_ = 0.0;
    double externalFileStart_ = 0.0;
    double clockRate_ = 1.0;  // secondi di file per secondo di montaggio (velocità del pezzo)
    QString idleMessage_;
    bool chromeVisible_ = true;  // vedi setChromeVisible
    QString audioNote_;    // es. "audio non disponibile"
    QString decoderText_;  // "Decodifica: GPU (D3D11VA)" / "Decodifica: software"

    double duration_ = 0.0;
    double position_ = 0.0;
    double displayedTime_ = 0.0;      // tempo del fotogramma visibile
    double frameDuration_ = 0.04;
    bool decoderAtDisplayed_ = false; // il decoder è subito dopo il fotogramma visibile
    bool playing_ = false;
    double windowStart_ = 0.0;  // vedi setPlaybackWindow()
    double windowEnd_ = 0.0;
    double speed_ = 1.0;        // vedi setSpeed()
    double baseSpeed_ = 1.0;
    bool loop_ = false;
    int volume_ = 100;
    bool muted_ = false;
    double playStart_ = 0.0;    // da dove è partita l'ultima riproduzione (per stop)
    bool hasPlayStart_ = false;

    core::CutSegment segment_;
    std::vector<core::TimeRange> ranges_;  // vedi setRanges()
    QString segmentNote_;  // spiegazione dell'ultima operazione su IN/OUT (es. IN agganciato)
    bool noteIsOutError_ = false;

    // Stato condiviso con i thread di lavoro.
    std::thread videoThread_;
    std::thread audioThread_;
    std::atomic<bool> stopWorkers_{false};
    std::atomic<double> decodeAvgMs_{0.0};  // tempo medio e massimo di decodifica di un fotogramma (thread del video)
    std::atomic<double> decodeMaxMs_{0.0};
    std::atomic<long long> skippedFrames_{0};  // fotogrammi già decodificati ma saltati perché in ritardo
    int queuedFrameCount();
    std::mutex queueMutex_;
    std::condition_variable queueSpace_;
    std::deque<std::shared_ptr<core::VideoFrame>> queue_;
    bool videoEnded_ = true;               // protetto da queueMutex_
    std::atomic<bool> audioEnded_{true};
    std::atomic<double> audioStart_{0.0};  // tempo del primo campione mandato alla scheda audio
    double audioFrom_ = 0.0;   // da dove parte la riproduzione (per il silenzio prima dell'audio, se comincia più avanti)
    double workerSpeed_ = 1.0;  // velocità della riproduzione in corso (ferma mentre i thread lavorano)
    std::atomic<float> gain_{1.0f};  // volume per il thread audio

    // Orologio: audio se c'è, altrimenti tempo reale.
    bool audioActive_ = false;
    bool audioClock_ = false;
    double wallBase_ = 0.0;
    std::chrono::steady_clock::time_point wallStart_;

private:
    // Solo per le prove (EditorVideoTests.exe e --smoke-test), che li raggiungono attraverso TestAccess (TestAccess.h).
    friend class TestAccess;
    QString statusText() const;  // es. "Decodifica: GPU (D3D11VA)"
    int standbyAdopted() const { return standbyAdopted_; }
};

}  // namespace editor::app
