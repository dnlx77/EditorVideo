#pragma once

#include "EditorCore/EditHistory.h"
#include "EditorCore/MediaProbe.h"
#include "EditorCore/Project.h"
#include "EditorCore/ProjectFile.h"
#include "EditorCore/SegmentExport.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QCache>
#include <QtCore/QHash>
#include <QtGui/QImage>
#include <QtWidgets/QMainWindow>

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <thread>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QAbstractNativeEventFilter;
class QAction;
class QDockWidget;
class QLabel;
class QMenu;
class QStackedWidget;
class QTabWidget;
class QListWidget;
class QThread;
class QTreeWidget;

namespace editor::core {
struct Waveform;
}

namespace editor::app {

class PlayerWidget;
class ThumbnailCache;
class ProxyManager;
class WaveformStore;
class ProgramMonitor;
class TextEditorPanel;
class PropertiesPanel;
class MixerPanel;
class VuMeter;
class TransitionListPanel;
class GroupListPanel;
class TransitionPreviewWidget;
class SequenceTimeline;

// Finestra principale: a sinistra i file del progetto; al centro l'anteprima del file scelto (Sorgente, dove si
// segnano IN e OUT) e quella del montaggio; in basso la sequenza dei pezzi.
class MainWindow : public QMainWindow
{
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    // Nuovo progetto con questo solo file (File > Apri).
    void openPath(const QString& path);
    // Aggiunge file al progetto (File > Aggiungi file). Vengono analizzati uno alla volta in background.
    void addFiles(const QStringList& paths);

    PlayerWidget* player() const { return player_; }  // anteprima di partenza (Sorgente)

    // Pannelli (File del progetto, Sorgente, Montaggio, Linea del tempo del montaggio): spostabili, ridimensionabili e
    // staccabili come finestre. La disposizione si salva chiudendo il programma.
    void restoreLayout();  // quella salvata (all'avvio); se un pannello finirebbe fuori dagli schermi, torna dentro
    void resetLayout();    // Finestra > Ripristina disposizione
    // Schermo intero di un pannello (doppio clic sull'immagine di un'anteprima); di nuovo, o Esc, per uscire.
    void toggleFullScreen(QDockWidget* dock);
    // La linea del tempo del montaggio di nuovo agganciata in basso, a tutta larghezza (menu Finestra, doppio clic sul
    // titolo quando è staccata, o lasciandola nella metà bassa della finestra).
    void redockTimeline();
    // Pannello della linea del tempo staccato e appena spostato: se il pulsante del mouse è stato rilasciato con il
    // cursore (coordinate dello schermo) nella metà bassa della finestra, si riaggancia in basso. true se l'ha fatto.
    bool redockTimelineIfDroppedLow(const QPoint& cursor, bool buttonDown);
    // Un controllo della linea del tempo staccata (ogni 50 ms, o dalle prove con valori finti): se il pulsante del mouse
    // è appena stato rilasciato dopo averla spostata, si guarda dove è stata lasciata (redockTimelineIfDroppedLow).
    void timelinePollStep(bool buttonDown, const QPoint& cursor);
    // Il titolo di un pannello agganciato evidenziato (mouse sopra: da lì si trascina).
    bool isTitleHighlighted(QDockWidget* dock) const;
    int timelineHeight() const { return timelineHeight_; }  // altezza da agganciata, da riprendere riagganciandola

    // File trascinati da Esplora file (o un progetto, o una cartella): sempre aggiunti all'elenco dei file; lasciati
    // sulla Sorgente vi si apre l'ultimo, sulla linea del tempo del montaggio vanno interi nella sequenza da `index`.
    enum class DropTarget
    {
        Files,
        Source,
        Sequence,
    };
    void dropFiles(const QStringList& paths, DropTarget target, int sequenceIndex = -1);
    const core::Project& project() const { return project_; }
    int currentClipId() const { return currentClipId_; }
    // Qualità dell'anteprima (menu dei player): 1 = file originali, 2, 4, 8 = proxy a quella frazione della risoluzione.
    // Qualità dell'anteprima di un file (1 = originale, 2, 4, 8 = proxy), indipendente da quella degli altri file.
    void setPreviewQuality(const QString& path, int divisor);
    // Cartella dei proxy: accanto al progetto (<nome>.proxy), o <cartella di lavoro>\proxy se mai salvato.
    QString proxyFolder() const;

    // Sequenza: comandi del menu Montaggio (usati anche dalle prove automatiche).
    void addToLayer();           // Maiusc+A: IN-OUT della Sorgente come pezzo su un livello video (V2, V3...) al cursore
    void addToSequence();        // A: IN-OUT della Sorgente (o il file intero) dopo il pezzo selezionato o in fondo
    void cutFromSequence();      // X: toglie IN-OUT della Sorgente dai pezzi di quel file
    void splitAtPlayhead();      // S: divide il pezzo sotto il cursore del montaggio
    void deleteSelection();      // Canc: il file (se il fuoco è sull'elenco dei file) o il pezzo selezionato
    void clearSequence();
    void selectClip(int id);

    // Audio della sequenza: comandi del menu Audio (usati anche dalle prove automatiche).
    // La traccia audio di tutta la sequenza diventa questo file. false, con un messaggio, se non si può usare.
    bool replaceAudio(const QString& path, bool showProblems = true);
    void restoreOriginalAudio();
    // Tracce audio (menu Audio e pulsanti "+" e "−" della linea del tempo). addAudioTrack restituisce l'id della traccia.
    int addAudioTrack();
    bool removeAudioTrack(int trackId);
    // La traccia audio dove mettere dei file nuovi: quella scelta, altrimenti la prima aggiunta, altrimenti una nuova.
    int audioTrackForNewClips();
    // Il tratto [in, out) di un file solo audio della Sorgente su una traccia audio, dal cursore del montaggio (è il
    // "Aggiungi al montaggio" dei file senza video).
    void addSourceAudioToTrack(const core::Clip& clip, double in, double out);
    // File audio (anche video, di cui si usa l'audio) sulla traccia `trackId` dal punto `seconds` della sequenza, uno
    // dopo l'altro dove c'è posto; i file entrano anche nell'elenco dei file. Restituisce quante clip ha messo.
    int addAudioFiles(const QStringList& paths, int trackId, double seconds);
    void addFilesToLayer(const QStringList& paths, int layerId, double seconds);  // video e immagini lasciati su un livello
    bool moveAudioClip(int clipId, int trackId, double position);
    bool trimAudioClip(int clipId, bool atStart, double value, bool ripple);
    // Scritte (step T3): livelli e scritte sopra la corsia video.
    int addTextLayer();
    // Togliere un livello video o una traccia audio con delle clip sopra le cancella: prima si chiede conferma (le prove
    // automatiche, che partono con un'opzione "--...", non la chiedono).
    static inline bool confirmRemovals = true;
    bool removeTextLayer(int layerId);
    void removeSelectedTextLayer();  // quello scelto sulla linea del tempo, altrimenti l'ultimo
    void groupSelection();           // G: gli oggetti scelti con Ctrl+clic diventano un gruppo
    // Al cursore del montaggio, 5 secondi, sul livello scelto (o dove c'è posto). Con `withEditor` si mostra subito il
    // pannello della scritta, col cursore nel testo; 0 se non è stata aggiunta.
    int addTextClip(bool withEditor = true);
    bool editTextClip(int clipId);   // sceglie la scritta e mostra il suo pannello (le modifiche valgono subito, con Annulla/Ripeti)
    // Cambia testo, stile, durata e dissolvenze della scritta; false e nessuna modifica se la durata non ci sta. Con
    // `merge` e se l'ultima modifica era un'altra di questo tipo sulla stessa scritta, ne continua la voce di Annulla
    // (il pannello: scrivere una frase è una sola modifica).
    bool applyTextEdit(const core::TextClip& edited, const std::vector<core::NamedTextStyle>* styles = nullptr, bool merge = false);
    void showTextPanel(int clipId, bool focusText);  // l'editor della scritta nel pannello Proprietà
    void refreshTextPanel();                          // la rimette in pari con la scritta scelta e col progetto
    // Pannello Proprietà (a destra): il contenuto segue l'oggetto scelto. Per i pezzi video sono le trasformazioni.
    void refreshPropertiesPanel(bool cursorOnly = false);  // cursorOnly: il cursore si è mosso (le maniglie del monitor non cambiano)
    // Il pezzo video (di V1 o di un livello) scelto da solo, con le sue trasformazioni e i fotogrammi chiave, e dove si trova il
    // cursore rispetto a lui (tempi nel file). Serve ai rombi e all'auto-key del pannello Proprietà.
    struct AnimTarget
    {
        // Che cos'è: un pezzo di V1, una scritta (tempi delle chiavi: secondi dall'inizio della scritta, quindi from = 0) o un pezzo
        // di un livello sopra V1.
        enum class Kind { Clip, Text, LayerPiece };
        bool valid = false;
        Kind kind = Kind::Clip;
        int id = 0;
        double from = 0.0;      // inizio e fine del pezzo nel file
        double to = 0.0;
        double sequenceStart = 0.0;  // dove inizia nella sequenza
        core::SpeedMap map{};   // da secondi del montaggio dal suo inizio a tempo del file (velocità e inverso; scritte: 1x)
        double fileTime = 0.0;  // il cursore nel file, limitato al pezzo
        bool inside = false;    // il cursore sta dentro il pezzo
        core::Transform base;
        core::TransformAnimation animation;
    };
    AnimTarget animationTarget() const;
    // Scrive trasformazione fissa e animazione del pezzo; true se è cambiato qualcosa.
    bool writeAnimTarget(const AnimTarget& target, const core::Transform& base, const core::TransformAnimation& animation);
    void applyAnimationAction(core::AnimGroup group, int action);
    // Cambia le chiavi di animazione del pezzo scelto da solo con `edit` (che riceve l'animazione e la trasformazione fissa e
    // dice se ha cambiato qualcosa): un passo di Annulla con l'etichetta `label`. false se non c'è un pezzo o non è cambiato niente.
    bool editAnimationKeys(const QString& label, const std::function<bool(core::TransformAnimation&, core::Transform&)>& edit);
    // L'editor grafico della curva del passaggio di una chiave (clic destro sul rombo → Curva → Personalizza…). I punti di
    // partenza vengono dal tipo di passaggio che la chiave ha adesso; con OK la chiave diventa una Bézier con i nuovi punti.
    void editKeyCurve(core::AnimGroup group, double time);
    std::array<double, 4> keyCurve(core::AnimGroup group, double time) const;
    bool applyKeyCurve(core::AnimGroup group, double time, const std::array<double, 4>& c);
    void refreshKeyRow();  // la riga dei rombi sulla linea del tempo segue il pezzo scelto
    // Cambia la trasformazione dei pezzi video scelti con `edit` (un campo alla volta: `field` unisce le modifiche di
    // seguito dello stesso campo in una voce di Annulla). false se nessun pezzo è cambiato.
    bool applyTransformEdit(const std::function<void(core::Transform&)>& edit, const std::string& field);
    // Un gesto dei manipolatori sul monitor (rilasciato): il pezzo `fragmentId` prende `transform`; un passo di Annulla.
    bool commitMonitorTransform(int fragmentId, const core::Transform& transform);
    bool commitMonitorLayerTransform(int pieceId, const core::Transform& transform);
    // Il gesto sul monitor di un pezzo con l'animazione: chiavi sul cursore per i parametri animati (false se il pezzo non è animato).
    bool commitAnimatedMonitorTransform(AnimTarget::Kind kind, int id, const core::Transform& edited);
    bool commitMonitorTextTransform(int clipId, const core::Transform& transform);
    // "Adatta" / "Riempi" sui pezzi scelti.
    void fitSelectedPieces(bool fill);
    // Velocità e inverso degli oggetti scelti e di quelli del loro gruppo (Project::setSpeed); un valore mancante resta com'è.
    void applySpeedEdit(std::optional<double> speed, std::optional<bool> reverse);
    // «Mantieni intonazione» e «Silenzia se inverso» (Project::setAudioSpeedOptions); un valore mancante resta com'è.
    void applyAudioSpeedEdit(std::optional<bool> keepPitch, std::optional<bool> muteWhenReversed);
    // La Sorgente mostra il file (il lettore) o l'anteprima della transizione scelta.
    void showSourcePlayer();
    std::vector<core::NamedTextStyle> availableTextStyles() const;  // del progetto e dell'elenco globale
    void keepTextStyles(const std::vector<core::NamedTextStyle>& styles);
    // La scritta trascinata sull'immagine del monitor: nuovo centro (0..1 del fotogramma).
    bool moveTextOnScreen(int clipId, double centerX, double centerY);
    // La posizione vera della scritta scelta (frazioni del fotogramma; un asse solo se l'altro è vuoto). Con la posizione animata
    // l'asse animato prende una chiave sul cursore; altrimenti la posizione va nel centro di stile e lo spostamento torna a zero.
    bool setTextPosition(std::optional<double> x, std::optional<double> y);
    // Transizioni (MainWindowTransitions.cpp)
    void refreshTransitions();  // le rimette sulla linea del tempo
    bool canDropTransition(int beforeFragment) const;
    void refuseTransition(int beforeFragment);
    int addTransition(const QString& type, int beforeFragment);
    double clampTransitionDuration(int id, double desired) const;
    bool changeTransitionDuration(int id, double duration);
    bool removeTransition(int id);
    void editTransition(int id);  // mostra le sue proprietà nel pannello Proprietà
    // Un controllo della pagina delle transizioni del pannello Proprietà è cambiato (vedi PropertiesPanel::onTransitionEdit).
    bool applyTransitionEdit(const std::string& type, const core::TransitionParams& params, double duration, bool crossfadeAudio,
                             const std::string& field);
    bool moveTextClip(int clipId, int layerId, double position);
    // Un video si sposta liberamente fra V1 e i livelli (V2, V3...): trascinato su un livello diventa un pezzo del livello
    // (in V1 resta uno spazio vuoto), trascinato su V1 torna nella sequenza.
    void liftFragmentToLayer(int fragmentId, int layerId, double position);
    void lowerPieceToV1(int pieceId, double position);
    bool trimTextClip(int clipId, bool atStart, double value);
    bool fadeTextClip(int clipId, double fadeIn, double fadeOut);  // le maniglie sulla linea del tempo
    void moveFragment(int fragmentId, double start);  // sposta un pezzo (spingendo i successivi se la spinta è accesa)
    void setTrackMuted(int trackId, bool muted);
    void setTrackSolo(int trackId, bool solo);
    void setTrackLevel(int trackId, double db);
    void setTrackPan(int trackId, double pan);
    void setMasterLevel(double db);
    void setTrackEffects(int trackId, const std::vector<core::AudioEffect>& effects);  // trackId -1 = Master
    void setJunctionLevel(const core::Project::Junction& junction, std::optional<double> db);  // pallino sulla giunzione
    void setEnvelope(bool fragment, int id, const std::vector<core::LevelPoint>& points);  // linea del livello di un pezzo o clip

    // Progetto salvato (.evproj). interactive = false: nessuna domanda né messaggio (prove automatiche; i file
    // mancanti vengono tolti) e il progetto non va nei recenti.
    bool openProject(const QString& path, bool interactive = true);
    bool saveProject();                                              // Ctrl+S (chiede dove, la prima volta)
    bool saveProjectAs(const QString& path, bool remember = true);  // senza chiedere niente
    QString projectPath() const { return projectPath_; }

    // Annulla / Ripeti (menu Modifica): tutte le modifiche a file, montaggio e audio.
    bool undo();
    bool redo();
    QString undoText() const;  // es. "Annulla Dividi pezzo"

    // Esporta il montaggio, o il solo IN-OUT se la sequenza è vuota (chiede dove salvare).
    void exportDialog();
    // Esportazione verso `target` senza chiedere niente; showResult = false per non mostrare il messaggio finale
    // (prove automatiche). false se non si può partire (niente da esportare, analisi o esportazione in corso).
    // slowDown rallenta di proposito i passi del primo secondo e mezzo (solo per le prove: così la finestra di
    // avanzamento compare anche con file piccoli).
    bool startExport(const QString& target, bool showResult, std::chrono::milliseconds slowDown = {});
    // Cosa verrebbe esportato adesso (vuoto = niente) e quanto dura.
    // Il progetto da esportare: com'è, o (con "Chiudi gli spazi vuoti") senza il vuoto vero; `closed` tiene la copia.
    const core::Project& exportSource(std::optional<core::Project>& closed) const;
    std::vector<core::ClipRanges> exportPlan() const;
    bool hasExportPlan() const;  // come !exportPlan().empty(), senza costruire il piano
    std::vector<core::ClipRanges> previewPlan();  // come exportPlan(), con le caratteristiche dei file già lette
    double frameDurationOf(int clipId) const;  // un fotogramma del video del file (1/30 s se non si sa)
    std::optional<double> knownFrameDurationOf(int clipId) const;  // std::nullopt se non si sa (ancora) o è solo audio

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    bool event(QEvent* event) override;

private:
    void createMenus();
    // Pezzi del costruttore, nell'ordine in cui vengono chiamati.
    QWidget* buildFilesPanel();
    QWidget* buildSourcePanel();
    void buildProgramMonitor();
    void setupProxies();
    QWidget* buildTimeline();
    QDockWidget* makeDock(const QString& title, const QString& name, QWidget* content);
    void buildDocks(QWidget* filesPanel, QWidget* sourcePanel, QWidget* sequencePanel);
    void buildFilesDock(QWidget* leftPanel);
    void buildPropertiesDock();
    void buildMixerDock();
    void setupDockAreas();
    void setupTimelineFloating();
    void setupDockAppearance();
    void openFile();
    void addFilesDialog();
    void showAbout();
    void showShortcuts();
    void saveLayout();
    void exitFullScreen();
    // Un pannello staccato (o la finestra) che non sta su nessuno schermo torna su quello principale.
    void keepOnScreen(QWidget* window);

    // Incrocio fra un separatore verticale e uno orizzontale dei pannelli: trascinandolo si cambiano insieme larghezza
    // e altezza. findCorner dice quali pannelli stanno ai lati dell'incrocio in `pos` (false se lì non c'è).
    struct CornerDrag
    {
        QDockWidget* left = nullptr;
        QDockWidget* right = nullptr;
        QDockWidget* top = nullptr;
        QDockWidget* bottom = nullptr;
        QPoint start;
        int leftWidth = 0;
        int rightWidth = 0;
        int topHeight = 0;
        int bottomHeight = 0;
    };
    bool findCorner(const QPoint& pos, CornerDrag& corner) const;
    QDockWidget* dockedPanelAt(const QPoint& pos) const;
    void showInfo(const core::MediaInfo& info);
    void replaceAudioDialog();
    void relinkAudio();
    void ungroupRefs(const std::vector<core::ObjectRef>& refs);  // lo stesso, per questi oggetti (menu dell'elenco dei gruppi)
    void ungroupSelection();  // U: scioglie il gruppo (o, se non è in gruppo, scollega l'audio del pezzo)
    void showGroupSelection();  // evidenzia nell'elenco dei gruppi ciò che è scelto sulla linea del tempo
    void refreshGroups();     // l'elenco dei gruppi (scheda Gruppi) dal progetto
    void showGroupStatus();   // nella barra di stato: il gruppo dell'oggetto scelto
    std::vector<core::ObjectRef> selectedRefs() const;  // gli oggetti scelti, per G e U
    void addAudioFilesDialog();  // al cursore, sulla traccia scelta (o su una nuova)
    // Durata dell'audio di un file; std::nullopt (con il motivo in `problem`) se non ha audio leggibile.
    std::optional<double> audioDurationOf(const std::string& path, QString* problem = nullptr);
    void requestAudioWaveforms();  // forme d'onda di tutte le clip audio
    int colorIndexFor(const std::string& path) const;  // colore di una clip audio: quello del file, se è nel progetto
    void openProjectDialog();
    bool saveProjectAsDialog();
    // Modifiche non salvate: chiede se salvarle. false = l'utente ha annullato.
    bool maybeSave();
    void setModified(bool modified);
    void updateTitle();
    void rememberRecent(const QString& path);
    void rebuildRecentMenu();
    core::ProjectView currentView() const;
    void resetProject();  // ferma le analisi e svuota tutto (prima di aprire un altro progetto)
    // Dopo una modifica fatta dall'utente: `before` è lo stato di prima, da ritrovare con Annulla.
    void recordEdit(const QString& label, const core::Project& before);
    // Per livello, muto e solo delle tracce audio: aggiorna la linea del tempo e il mix senza fermare la riproduzione.
    void recordMixEdit(const QString& label, const core::Project& before);
    // Come recordEdit, per le modifiche che non toccano la sequenza (nessun aggiornamento dell'interfaccia).
    void recordHistory(const QString& label, const core::Project& before);
    // Modifiche fatte di fila con lo stesso controllo (un cursore, una casella, il testo di una scritta): una sola voce di Annulla.
    struct MergedEdit
    {
        std::string key;        // cosa si stava cambiando (campo e pezzi); vuota = non si unisce
        std::size_t count = 0;  // quante voci aveva Annulla dopo quella modifica
    };
    // true se la modifica `key` prolunga l'ultima voce di Annulla: stessa chiave, voce `label` ancora in cima e dopo non è
    // successo altro. Va chiesto prima di cambiare il progetto: la copia di prima serve solo se è false.
    bool continuesEdit(const MergedEdit& last, const std::string& key, const QString& label) const;
    // Dopo la modifica: senza `before` prolunga l'ultima voce, altrimenti ne registra una nuova `label`; poi ricorda la chiave.
    void finishMergedEdit(MergedEdit& last, std::string key, const QString& label, const std::optional<core::Project>& before);
    void updateUndoActions();
    void afterHistoryChange(const QString& message);
    // Comandi di spostamento: vanno all'anteprima attiva.
    void stepFrame(int direction);
    // Chiama `action` con l'anteprima attiva (il Montaggio o la Sorgente: hanno gli stessi comandi di spostamento).
    template <typename Action>
    void onActiveMonitor(Action&& action)
    {
        if (programActive_)
            action(*program_);
        else
            action(*player_);
    }
    // I quattro pannelli, per i cicli che li trattano tutti.
    std::array<QDockWidget*, 7> docks() const
    {
        return {filesDock_, sourceDock_, programDock_, propertiesDock_, colorDock_, mixerDock_, timelineDock_};
    }
    // Audio, formato e ricodifica con cui si esporta o si calcola l'anteprima dell'esportazione.
    struct ExportSettings
    {
        core::AudioEdit audio;
        core::ProjectFormat format;
        core::ReencodeOptions reencode;
        std::shared_ptr<const core::TextRenderer> textRenderer;  // tiene vive le scritte di reencode.textRenderer
    };
    // `drawText`: disegna davvero le scritte (per esportare); senza, basta sapere dove sono (per le anteprime).
    ExportSettings exportSettings(bool drawText = false) const;
    // Le scelte dell'encoder e dell'audio ricordate fra una volta e l'altra (QSettings "esportazione/...").
    void loadExportChoices();
    void saveExportChoices();
    QSize frameSize() const;  // misure dei fotogrammi del progetto (1920 x 1080 se non c'è un formato)
    // Zoom della linea del tempo dell'anteprima attiva (factor > 1 ingrandisce, 0 = Adatta).
    void zoomTimeline(double factor);
    void stepToMark(int direction);  // Sorgente: fotogramma chiave; Montaggio: inizio dei pezzi
    void seekEnd();
    void setPlaying(bool playing);
    void updateExportAction();

    // Progetto e sequenza
    void removeClip(int id, const QString& undoLabel = {});  // undoLabel vuoto: non si annulla (es. file illeggibile)
    void refreshClipList();
    void sequenceChanged();
    void refreshTimeline();
    void updateMeters();
    void syncQualityMenus();  // i menu della qualità mostrano quella del file nella Sorgente e del pezzo nel Montaggio
    void addKeyframeRows();  // aggiunge il blocco successivo di fotogrammi chiave all'elenco
    void refreshWaveforms();  // solo le forme d'onda dei blocchi (quando ne finisce una)
    // Formato del progetto: se non c'è ancora e il montaggio ha dei pezzi, quello del file del primo pezzo.
    void ensureProjectFormat();
    // Caratteristiche dei flussi di un file (lette una volta e tenute da parte); nullptr se il file non si legge.
    const core::MediaSignature* signatureFor(const std::string& path);
    void projectSettingsDialog();  // Montaggio > Impostazioni del progetto
    void updateSourceBands();
    void startNextProbe();
    // Un file nuovo nel progetto: in coda per l'analisi e con la forma d'onda da calcolare.
    void analyzeNewFile(int clipId, const std::string& path);
    int selectedClipId() const;
    void setProgramActive(bool active);

    // Comandi di riproduzione: vanno all'anteprima usata per ultima.
    void togglePlay();
    void seekRelative(double seconds);
    void seekStart();
    void shuttle(int direction);  // J (-1) / L (+1): spola, vedi core::shuttleSpeed
    void stopPlayback();          // ferma e torna dove era partita la riproduzione

    struct ExportOutcome
    {
        std::optional<core::ExportResult> result;
        QString error;
        bool cancelled = false;
    };
    void showExportResult(const ExportOutcome& outcome, const QString& target);

    QWidget* filesPanel_ = nullptr;     // contenuto del pannello dei file
    QWidget* filesTabs_ = nullptr;      // Informazioni / Fotogrammi chiave
    QWidget* sequencePanel_ = nullptr;  // contenuto del pannello della linea del tempo
    QDockWidget* filesDock_ = nullptr;
    QDockWidget* sourceDock_ = nullptr;
    QDockWidget* programDock_ = nullptr;
    QDockWidget* timelineDock_ = nullptr;
    QDockWidget* propertiesDock_ = nullptr;
    QDockWidget* colorDock_ = nullptr;
    TextEditorPanel* textPanel_ = nullptr;
    PropertiesPanel* propertiesPanel_ = nullptr;
    MixerPanel* mixerPanel_ = nullptr;
    QDockWidget* mixerDock_ = nullptr;
    MergedEdit transitionMerge_;  // ultima modifica delle transizioni, per unire quelle di fila
    bool propertiesFollowCursor_ = false;  // il pannello mostra un pezzo scelto da solo: i valori e i rombi seguono il cursore
    MergedEdit transformMerge_;  // ultima modifica delle trasformazioni, per unire quelle di fila
    QTabWidget* leftTabs_ = nullptr;        // il blocco in alto a sinistra ha tre schede: File del progetto, Transizioni e Gruppi
    TransitionListPanel* transitionPanel_ = nullptr;
    GroupListPanel* groupPanel_ = nullptr;  // terza scheda del blocco a sinistra
    TransitionPreviewWidget* transitionPreview_ = nullptr;
    QStackedWidget* sourceStack_ = nullptr;  // il lettore della Sorgente o l'anteprima della transizione
    MergedEdit textMerge_;  // ultima modifica del pannello delle scritte, per unire quelle di fila
    QDockWidget* fullScreenDock_ = nullptr;
    QByteArray layoutBeforeFullScreen_;  // disposizione da ritrovare uscendo dallo schermo intero
    std::optional<CornerDrag> cornerDrag_;  // si sta trascinando un incrocio fra separatori
    // «Normalizza» sul Master: la misura del picco di tutto il mix, in un thread, e il guadagno che ne viene (vedi runNormalize).
    void scheduleNormalize();
    void runNormalize();
    QTimer* normalizeTimer_ = nullptr;
    std::thread normalizeThread_;
    std::atomic<bool> cancelNormalize_{false};
    int normalizeGeneration_ = 0;
    QTimer* meterTimer_ = nullptr;          // aggiorna i vu-meter del Mixer (vedi updateMeters)
    QElapsedTimer meterClock_;
    QTimer* timelinePoll_ = nullptr;        // controlla la linea del tempo staccata (vedi timelinePollStep)
    QWidget* dockPreview_ = nullptr;        // dove andrà la linea del tempo se la si lascia adesso
    std::unique_ptr<QAbstractNativeEventFilter> titleDoubleClick_;  // doppio clic sul titolo di Windows (vedi .cpp)
    void showDockPreview(bool visible);
    bool timelinePollAutomatic_ = true;
    std::optional<QPoint> testCursor_;
    std::function<void(void* hwnd, QPoint grab)> nativeDragForTest_;
    QPoint cursorNow() const;
    // Trascinamento dal titolo della linea del tempo agganciata: lo fa Windows, non Qt (vedi startTimelineDrag).
    bool titlePressed_ = false;
    QPoint titlePressGlobal_;
    QPoint titlePressLocal_;
    void startTimelineDrag(const QPoint& global, const QPoint& local);
    bool nativeMoveLoop_ = false;
    bool movedByWindows_ = false;  // Windows sta spostando la finestra staccata (da WM_ENTERSIZEMOVE fino al rilascio)
    // Rilasciata nella metà bassa: si riaggancia quando nessun trascinamento è più in corso (né quello di Qt, che riceve
    // il rilascio dopo che il pulsante si è alzato, né lo spostamento della finestra fatto da Windows).
    void finishTimelineDrop(const QPoint& cursor, int attempts);
    bool pollButtonDown_ = false;
    QPoint pollPressPos_;                   // dov'era la linea del tempo staccata quando è stato premuto il pulsante
    void setTitleHighlight(QDockWidget* dock, bool highlighted);
    bool updateTitleHover(QDockWidget* dock, QEvent* event);  // eventi del mouse sul pannello: evidenzia il titolo
    int timelineHeight_ = 230;              // ultima altezza della linea del tempo agganciata
    bool timelineRedocking_ = false;        // riagganciata da poco: l'altezza giusta arriva dopo (vedi redockTimeline)
    void applyTimelineHeight();
    bool cornerCursor_ = false;
    QListWidget* clipList_ = nullptr;
    QTreeWidget* infoTree_ = nullptr;
    QLabel* keyframeTitle_ = nullptr;
    QTreeWidget* keyframeList_ = nullptr;
    std::vector<double> keyframeTimes_;  // quelli del file mostrato, a blocchi in keyframeList_ (vedi addKeyframeRows)
    PlayerWidget* player_ = nullptr;
    ProgramMonitor* program_ = nullptr;
    SequenceTimeline* timeline_ = nullptr;
    QLabel* sequenceLabel_ = nullptr;
    VuMeter* masterMeter_ = nullptr;  // vu-meter del Master, a sinistra della linea del tempo
    QAction* openAction_ = nullptr;
    QAction* exportAction_ = nullptr;
    QAction* removeClipAction_ = nullptr;
    QAction* originalAudioAction_ = nullptr;
    QAction* removeTrackAction_ = nullptr;
    QAction* removeTextLayerAction_ = nullptr;
    QAction* editTextAction_ = nullptr;
    QAction* cropAction_ = nullptr;       // «Ritaglia sul monitor» (W)
    QAction* thirdsAction_ = nullptr;     // «Griglia dei terzi sul monitor»
    QAction* transformAction_ = nullptr;  // «Trasforma sul monitor» (Q): i manipolatori del monitor
    QMenu* recentMenu_ = nullptr;
    QAction* undoAction_ = nullptr;
    QAction* redoAction_ = nullptr;

    core::Project project_;
    std::map<int, core::MediaInfo> clipInfo_;  // analisi dei file del progetto, per id
    std::map<std::string, std::shared_ptr<const core::MediaSignature>> signatures_;  // vedi signatureFor (per percorso)
    int currentClipId_ = 0;                    // file mostrato nella Sorgente (0 = nessuno)
    QString currentPath_;                      // il suo percorso (nativo)
    bool updatingList_ = false;                // mentre si ricostruisce l'elenco dei file
    bool pushPieces_ = true;                   // Montaggio > Spingi i pezzi successivi
    bool programActive_ = false;               // Spazio e frecce vanno all'anteprima del montaggio

    core::EditHistory history_;

    // Miniature della timeline, calcolate in background (vedi ThumbnailCache).
    std::unique_ptr<ThumbnailCache> thumbnails_;

    // File di progetto
    QString projectPath_;      // vuoto = mai salvato
    bool modified_ = false;    // modifiche non salvate
    bool loading_ = false;     // si sta aprendo un progetto: le modifiche non contano
    std::optional<core::ProjectView> pendingView_;  // IN e OUT della Sorgente, da rimettere dopo l'analisi
    std::map<int, double> savedDurations_;          // durata dei file nel progetto salvato (per avvisare se cambia)

    std::deque<int> probeQueue_;  // file in attesa di analisi
    int probingClipId_ = 0;
    QThread* probeThread_ = nullptr;
    std::atomic<bool> cancelProbe_{false};

    // Forme d'onda dei file (per percorso), calcolate una alla volta in background e tenute da parte.
    std::unique_ptr<WaveformStore> waveforms_;

    // Proxy per l'anteprima (vedi ProxyManager): la qualità scelta nel menu dei player e la cartella dei proxy.
    std::unique_ptr<ProxyManager> proxies_;
    void updateProxies();         // cartella giusta e proxy mancanti chiesti (prima quello del file nella Sorgente)
    void proxyChanged(const QString& original);  // proxy pronto: le anteprime che mostrano quel file lo usano
    void deleteProxies();         // File > Elimina i proxy
    // Cartella di lavoro: dove si aprono i salvataggi di progetti ed esportazioni (vedi workFolder in .cpp).
    void chooseWorkFolder();

    QThread* exportThread_ = nullptr;
    core::ReencodeOptions reencodeOptions_;
    std::atomic<bool> cancelExport_{false};
    bool lastExportOk_ = false;
    QString lastExportProblem_;

private:
    // Solo per le prove (EditorVideoTests.exe e --smoke-test), che li raggiungono attraverso TestAccess (TestAccess.h).
    friend class TestAccess;
    ProgramMonitor* programMonitor() const { return program_; }
    SequenceTimeline* sequenceTimeline() const { return timeline_; }
    // Il controllo periodico vero si spegne e i passi li dà la prova.
    void setTimelinePollAutomatic(bool automatic) { timelinePollAutomatic_ = automatic; }
    // La posizione del cursore (al posto di quella vera) e chi fa lo spostamento della finestra
    // staccata al posto di Windows (riceve la finestra e il punto in cui è stata presa).
    void setTestCursor(std::optional<QPoint> cursor) { testCursor_ = cursor; }
    void setNativeDragForTest(std::function<void(void* hwnd, QPoint grab)> drag) { nativeDragForTest_ = std::move(drag); }
    bool isDockPreviewVisible() const { return dockPreview_ != nullptr && dockPreview_->isVisible(); }
    bool isPanelFullScreen() const { return fullScreenDock_ != nullptr; }
    QDockWidget* sourceDock() const { return sourceDock_; }
    QDockWidget* programDock() const { return programDock_; }
    QDockWidget* filesDock() const { return filesDock_; }
    QDockWidget* timelineDock() const { return timelineDock_; }
    QDockWidget* propertiesDock() const { return propertiesDock_; }
    QDockWidget* colorDock() const { return colorDock_; }
    QString currentFile() const { return currentPath_; }
    int previewQuality(const QString& path) const;
    // Toglie l'audio dei pezzi nel tratto (tempi della sequenza), come un passo di Annulla.
    void muteRangeForTest(double from, double to);
    TextEditorPanel* textPanel() const { return textPanel_; }
    PropertiesPanel* propertiesPanel() const { return propertiesPanel_; }
    MixerPanel* mixerPanel() const { return mixerPanel_; }
    VuMeter* masterMeter() const { return masterMeter_; }
    QTabWidget* leftTabs() const { return leftTabs_; }
    TransitionListPanel* transitionPanel() const { return transitionPanel_; }
    GroupListPanel* groupPanel() const { return groupPanel_; }
    QStackedWidget* sourceStack() const { return sourceStack_; }
    TransitionPreviewWidget* transitionPreview() const { return transitionPreview_; }
    // Forme d'onda ancora da calcolare (0 = tutte pronte).
    int pendingWaveforms() const;
    bool isModified() const { return modified_; }
    // Miniature della timeline ancora da preparare, e quante sono pronte.
    int pendingThumbnails() const;
    int readyThumbnails() const;
    bool isExporting() const { return exportThread_ != nullptr; }
    bool lastExportSucceeded() const { return lastExportOk_; }
    QString lastExportProblem() const { return lastExportProblem_; }  // "annullata" o il messaggio d'errore
    double exportLength();  // durata del file che si esporterebbe
};

// Testo con le versioni di Qt e FFmpeg, usato nella barra di stato e in "Informazioni".
QString versionSummary();

}  // namespace editor::app
