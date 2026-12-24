
#ifndef _APP_WINDOW_H_
#define _APP_WINDOW_H_

#include "Application/Views/ConsoleView.h"
#include "Application/Views/GrooveView.h"
#include "Application/Views/InstrumentView.h"
#include "Application/Views/MixerView.h"
#include "Application/Views/ClipView.h"
#include "Application/Views/NullView.h"
#include "Application/Views/ProjectView.h"
#include "Application/Views/SongView.h"
#include "Application/Views/TableView.h"
#include "Application/Views/ViewData.h"
#include "Foundation/Observable.h"
#include "System/Process/SysMutex.h"
#include "System/io/Status.h"
#include "UIFramework/SimpleBaseClasses/GUIWindow.h"

#include <vector>
#include <string>

#define PROP_INVERT 0x80

class AppWindow : public GUIWindow, I_Observer, Status {
  protected:
    AppWindow(I_GUIWindowImp &imp);
    virtual ~AppWindow();

  public:
    // trk2als: lo que llegó del controlador MIDI (en el hilo de la interfaz)
    static void DispatchMidi();
    // trk2als: la entrada y la salida de audio (un timer de medio segundo)
    static void AudioTick();
    enum { AUDIO_TICK_CODE = 0x4155 };
    static void CaptureFromSurface();   // trk2als: NOTES del Maschine Mikro (como R2)
    static void AutoRecFromSurface();
    static int ClipFromSurface(int op, int arg);
    static bool ModalFromSurface(int d, bool ok, bool cancel);   // trk2als: la ventanita abierta, desde el Mikro   // trk2als: PATTERN del Maschine Mikro (la vista del clip)   // trk2als: AUTO del Maschine Mikro (como Y + Start en el instrumento)
    void stickTick();   // trk2als: las palancas siguen al instrumento seleccionado
    // trk2als: Chancho dentro del plugin de Live (ver plugin/world): lo que el
    // plugin necesita ver y hacer, siempre desde el hilo de la interfaz
    ViewData *HostData() { return _viewData; }
    InstrumentView *HostInstrumentView() { return _instrumentView; }
    bool HostShowInstrument(int track);   // el cursor en esa pista y su instrumento en pantalla
    void HostDraw(View *v);               // dibujar ya esa vista (toda) en la pantalla

    static AppWindow *Create(GUICreateWindowParams &);
    void LoadProject(const Path &path);
    void SaveLastProject(const Path &p);
    void CloseProject();

    virtual void Clear(bool all = false);
    virtual void ClearRect(GUIRect &rect);
    virtual void SetColor(ColorDefinition cd);
    void SetDirty();
    void ReloadTheme();   // trk2als: el tema cambió (Config::ApplyTheme)

    // trk2als: capa de figuras (pinceles) sobre la rejilla de caracteres.
    // Coordenadas de 640x480. Las figuras se quedan hasta ClearShapes(); al
    // cambiar de pantalla se borran solas. Se dibujan encima del fondo de las
    // celdas y debajo de su texto.
    bool SupportsShapes();
    void ClearShapes();
    void ClearShapesAbove(int y);   // trk2als: quita las figuras que caben arriba de y (la barra)
    void AddRect(int x, int y, int w, int h, GUIColor color, int radius = 0,
                 int thick = 0);
    void AddText(int x, int y, const char *text, GUIColor color, int scale = 1);
    // trk2als: capas para las ventanas (0 = la pantalla, 1 = su ventana, 2 =
    // la ventana de la ventana...). Cada capa va encima de la anterior, con
    // su texto de rejilla debajo
    int ShapeLayer() { return _layer; }
    void SetShapeLayer(int l) { _layer = l < 0 ? 0 : (l > 3 ? 3 : l); }
    void TrimShapeLayers(int keep);   // borra las capas más hondas que 'keep'
    GUIColor GetColor(ColorDefinition cd);

  protected: // GUIWindow implementation
    virtual bool onEvent(GUIEvent &event);
    virtual void onUpdate();
    virtual void LayoutChildren();
    virtual void Flush();
    virtual void Redraw();

    // override draw string to avoid going too far off
    // the screen.
    virtual void DrawString(const char *string, GUIPoint &pos,
                            GUITextProperties &props, bool overlay = false);

    // I_Observer implementation

    virtual void Update(Observable &o, I_ObservableData *d);

    // Status implementation

    virtual void Print(char *);

    void defineColor(const char *colorName, GUIColor &color);
    void applyThemeColors();

    void onQuitApp();

  private:
    View *_currentView;
    // trk2als: botones como en Joy2Live (LSDJ): Select para zonas y edición,
    // B + Select / B + Start para mute y solo. Se traducen a lo que ya
    // entienden las pantallas (R = zonas, L = marcar/pegar)
    bool _bGesture;      // B se sostuvo antes de Select/Start
    bool _selectFirst;   // Select se sostuvo antes que B
    void joyButton(unsigned short v, bool pressed, bool repeat);
    void captureNow();   // trk2als: Select + estrella
    void recordNow();    // trk2als: la estrella: grabar (lo de Y + Start)
    // trk2als: modo tocar (L2 + R2)
    void tocarToggle();
    bool tocarButton(unsigned short v, bool pressed, bool repeat);
    int tocarChannel();
    void tocarNoteOn(int k);
    void tocarNoteOff(int k);
    void tocarAllOff();
    void tocarTick();   // el rasgueo: las notas que faltan del acorde
    int _tocarCh[8];
    std::vector<int> _tocarNotes[8];   // lo que suena de cada botón (una nota o el acorde)
    struct StrumPend { int k, ch, note; I_Instrument *in; unsigned long due; };
    std::vector<StrumPend> _strum;
    std::vector<int> _tocarPrev;       // el último acorde (para conducir las voces)
    void midiAction(int action, int value);   // trk2als: el controlador (Proyecto > Controlador)
    unsigned short joyLegacy(unsigned short phys);
    void joyStep(unsigned short dir);
    void duckScan();   // trk2als
    bool globalUndo(bool redo);            // trk2als: Select + L / R en cualquier pantalla
    static bool globalUndoCb(bool redo);
    static AppWindow *self_;
    ViewData *_viewData;
    SongView *_songView;
    ProjectView *_projectView;
    InstrumentView *_instrumentView;
    TableView *_tableView;
    GrooveView *_grooveView;
    NullView *_nullView;
    MixerView *_mixerView;
    ClipView *_clipView;

    Path _root;

    bool _isDirty;
    bool _closeProject;
    bool _loadAfterSaveAsProject;
    bool _loadAfterResume;
    bool _shouldQuit;
    unsigned short _mask;
    unsigned long _lastA;
    unsigned long _lastB;
    char _statusLine[80];
    std::string _newProjectToLoad;
    unsigned char _charScreen[1200];
    unsigned char _charScreenProp[1200];
    unsigned char _preScreen[1200];
    unsigned char _preScreenProp[1200];

    struct Shape {
        int type; // 0 = rectángulo, 1 = texto
        int x, y, w, h, radius, thick, scale;
        GUIColor color;
        std::string text;
        Shape() : type(0), x(0), y(0), w(0), h(0), radius(0), thick(0),
                  scale(1), color(0, 0, 0) {}
    };
    std::vector<Shape> _shapes;
    std::vector<Shape> _layers[4];   // [0] no se usa: es _shapes
    int _layer;
    std::vector<Shape> &target() { return _layer == 0 ? _shapes : _layers[_layer]; }
    void markCells(std::vector<Shape> &v);
    void paintShapes(std::vector<Shape> &v);
    bool _shapeCells[1200];     // celdas tapadas por figuras en este cuadro
    bool _prevShapeCells[1200]; // ... y en el anterior (hay que redibujarlas)
    // trk2als: pantalla de arranque (Chancho 6); SPLASH en config.xml (ms, 0 = sin)
    unsigned long _splashUntil;
    bool _splashDrawn;
    void drawSplash();
    // trk2als: pantalla de carga (al abrir un proyecto): nombre, barra,
    // cuántos audios van y el que se está cargando
    void drawLoading(const char *what, const char *file);
    static void loadProgress(const char *name);
    std::string _loadName;
    int _loadN, _loadTotal;
    bool _loadDrawn;
    // trk2als: ayuda en reposo. Si uno no toca nada HELPIDLE ms (config.xml,
    // 3000 por omisión, 0 = nunca) con la música parada, aparece un recuadro
    // con los atajos de la pantalla, encima de todo. El botón que lo cierra no
    // hace nada más.
    std::vector<Shape> _overlay;
    bool _overlayOn;
    bool _overlayDirty;
    bool _helpShown;            // ya salió en este rato quieto
    unsigned long _lastInput;
    unsigned short _swallow;    // botones que cerraron la ayuda (se ignoran al soltar)
    int _helpIdleMs;
    unsigned short _helpMask;   // L2 / R2 / ayuda apretados
    bool _r2Solo;               // R2 sin L2: al soltarlo, captura la automatización
    bool _l2Solo;               // L2 sin R2: al soltarlo, prende / apaga las pre-escuchas
    void showHelp();
    void hideHelp();
    bool _shapesDirty;          // las figuras cambiaron: redibujar sus celdas
    bool _prevShapesOn;
    bool _prevViewShapesOn;

    static GUIColor backgroundColor_;
    static GUIColor normalColor_;
    static GUIColor borderColor_;
    static GUIColor songviewfeColor_;
    static GUIColor songview00Color_;
    static GUIColor highlight2Color_;
    static GUIColor highlightColor_;
    static GUIColor consoleColor_;
    static GUIColor cursorColor_;
    static GUIColor playColor_;
    static GUIColor muteColor_;
    static GUIColor rownumberColor_;
    static GUIColor rownumber2Color_;
    static GUIColor majorbeatColor_;
    static GUIColor columnTitleColor_;
#define LAST_PROJECT_NAME "bin:last_project"

    ColorDefinition colorIndex_;

    static int charWidth_;
    static int charHeight_;

    SysMutex drawMutex_;

    Path GetLastProjectPath();
};

#endif
