
#ifndef _VIEW_H_
#include <string>
#define _VIEW_H_

#include "Application/Model/Config.h"
#include "Application/Model/Project.h"
#include "Application/Player/Player.h"
#include "Foundation/T_SimpleList.h"
#include "I_Action.h"
#include "UIFramework/Interfaces/I_GUIGraphics.h"
#include "UIFramework/SimpleBaseClasses/GUIWindow.h"
#include "ViewEvent.h"
#ifdef SDL2
#include <SDL2/SDL.h>
#else
#include <SDL/SDL.h>
#endif

#define VU_METER_HEIGHT 8
#define VU_METER_CLIP_LEVEL 7
#define VU_METER_WARN_LEVEL 5

enum GUIEventPadButtonMasks {
    EPBM_LEFT = 1,
    EPBM_DOWN = 2,
    EPBM_RIGHT = 4,
    EPBM_UP = 8,
    EPBM_L = 16,
    EPBM_B = 32,
    EPBM_A = 64,
    EPBM_R = 128,
    EPBM_START = 256,
    EPBM_SELECT = 512,
    EPBM_DOUBLE_A = 1024,
    EPBM_DOUBLE_B = 2048,
    EPBM_X = 4096,   // trk2als
    EPBM_Y = 8192
};

enum ViewType {
    VT_SONG,
    VT_PROJECT,
    VT_INSTRUMENT,
    VT_TABLE,  // Table screen (bajo el clip)
    VT_TABLE2, // Table screen under instrument
    VT_GROOVE,
    VT_MIXER,
    VT_CLIP   // trk2als: piano roll del clip MIDI
};

enum ViewMode {
    VM_NORMAL,
    VM_NEW,
    VM_CLONE,
    VM_SELECTION,
    VM_MUTEON,
    VM_SOLOON
};

enum ColorDefinition {
    CD_BACKGROUND,
    CD_NORMAL,
    CD_BORDER,
    CD_HILITE1,
    CD_HILITE2,
    CD_CONSOLE,
    CD_CURSOR,
    CD_PLAY,
    CD_MUTE,
    CD_SONGVIEWFE,
    CD_SONGVIEW00,
    CD_ROW,
    CD_ROW2,
    CD_MAJORBEAT,
    CD_COL_TITLE
};

enum ViewUpdateDirection { VUD_LEFT = 0, VUD_RIGHT, VUD_UP, VUD_DOWN };

class View;
class ModalView;

typedef void (*ModalViewCallback)(View &v, ModalView &d);

class View : public Observable {
  public:
    View(GUIWindow &w, ViewData *viewData);
    View(View &v);

    void SetFocus(ViewType vt) {
        viewType_ = vt;
        hasFocus_ = true;
        OnFocus();
    };

    void LooseFocus() { hasFocus_ = false; };

    void Clear();

    void ProcessButton(unsigned short mask, bool pressed);

    void Redraw();

    // Override in subclasses

    virtual void DrawView() = 0;
    virtual void OnPlayerUpdate(PlayerEventType, unsigned int currentTick) = 0;
    virtual void OnFocus() = 0;
    virtual void AnimationUpdate() {}
    // trk2als: un empujón de tiempo (cuando la ventana se repinta sola); llega
    // también a las ventanas abiertas encima
    virtual bool Tick() { return false; }   // true: hay que repintar
    bool TickChain();
    // trk2als: la vista recibe los botones tal cual (Select, L, R, X, Y), sin
    // la traducción a los atajos de LGPT; pressedButton_ = el que se acaba de apretar
    virtual bool WantsRawButtons() { return false; }
    // trk2als: Select + L deshace y Select + R rehace (si la pantalla lo tiene)
    virtual bool Undo(bool redo) { return false; }
    // trk2als: la pantalla toma los botones tal cual antes que el mapeo de LGPT
    virtual bool InterceptButton(unsigned short phys, unsigned short v, bool pressed,
                                 bool repeat) { return false; }
    // trk2als: si cambiaron la escala, ofrece pasar las notas (Fit to Scale)
    void checkScaleChange();
    void FitScaleAnswer(bool yes);
    static unsigned short pressedButton_;
    static unsigned short physMask_;   // los botones de verdad (antes de traducirlos a LGPT)
    // trk2als: B + A sostenidos + el clic de una palanca: fuera las curvas que
    // mueve esa palanca (y lo que B + A iba a hacer al soltar ya no). 0 = aquí no
    virtual const char *StickBA(int p) { (void)p; return 0; }
    // trk2als: modo tocar (L2 + R2): la cruceta y A B X Y tocan la pista del
    // cursor. Botón k: 0..3 = cruceta abajo, izquierda, arriba, derecha; 4..7 =
    // B, Y, X, A (el mismo dibujo). Octava (melódico) o banco de pads (kit)
    static bool tocarOn_;
    static int tocarOct_, tocarBank_, tocarLit_, tocarLast_;
    static bool tocarChord_;   // R2 sostenido: acordes
    static int tocarStrum_;    // rasgueo: 0 no, 1 poco, 2 medio, 3 mucho
    static int noteVel_;       // la velocity de la última nota que se puso o editó en un clip (la usa el modo tocar)
    // el acorde (tríada de la escala) del botón k: sus 3 notas desde la octava;
    // 'name' (opcional) su nombre ("Cm"). false: no hay (kit, sin instrumento)
    static bool TocarTriad(ViewData *vd, int ch, int k, int out[3], char *name = 0);
    // el nombre de una nota como en la escala del proyecto (en Off, la mayor)
    static std::string TocarName(ViewData *vd, int pitch, bool withOct = true);
    // la nota que toca el botón k en la pista ch (-1: nada); kit: si es un kit
    static int TocarNote(ViewData *vd, int ch, int k, bool *kit = 0);
    static bool selChord_;   // trk2als: Select se usó con el clic de una palanca: al soltarlo no es un toque

    void SetDirty(bool dirty);

    // Primitive locking mechanism

    bool Lock();
    void WaitForObject();
    void Unlock();

    // Char based draw routines

    virtual void SetColor(ColorDefinition cd);
    virtual void ClearRect(int x, int y, int w, int h);
    // trk2als: pinceles, en pixeles de 640x480 (una celda de texto = 16x16)
    bool SupportsShapes();
    bool HasModal() { return modalView_ != 0; };
    // trk2als: una superficie (el Mikro) maneja la ventanita abierta: d = ±1
    // (perilla), ok (clic), cancel (círculo). false si no hay ventanita
    bool SurfaceModal(int d, bool ok, bool cancel);
    // trk2als: todas las ventanas abiertas se dibujan con figuras (dejan ver
    // las figuras de la pantalla)
    bool ModalChainShapes();
    void ClearShapes();
    void FillRect(int x, int y, int w, int h, GUIColor c, int radius = 0);
    void FrameRect(int x, int y, int w, int h, GUIColor c, int radius = 0,
                   int thick = 2);
    void DrawText(int x, int y, const char *txt, GUIColor c, int scale = 1); // scale 0 = letra chica 8x12
    void DrawTextUp(int x, int y, const char *txt, GUIColor c); // trk2als: de lado (de abajo hacia arriba); x, y: arriba a la izquierda
    GUIColor ColorOf(ColorDefinition cd);
    static GUIColor Mix(GUIColor a,GUIColor b,int amount);
    int GridPct(int p);   // trk2als: en fondos claros, los grises de rejilla más marcados
    static GUIColor LinkGreen();
    static bool ThemeColor(const char *key, GUIColor &out, int idx = 0);

    virtual void DrawString(int x, int y, const char *txt,
                            GUITextProperties &props);

    void DoModal(ModalView *view, ModalViewCallback cb = 0);

    void EnableNotification();
    void SetNotification(const char *notification, int offset = 2);
    // trk2als: el aviso ya pasó y hay que redibujar para quitarlo (una vez)
    bool NoticeExpired();
    virtual bool NoticeText(std::string &out);
    // trk2als: dónde va el aviso en esta pantalla (true: escrito encima, sin
    // franja, con su última línea en x,y y a lo más maxChars por línea)
    virtual bool NoticePos(int &x, int &y, int &maxChars) { return false; }
    // trk2als: el color de cada pista (config.xml: TRACKCOLORS)
    GUIColor TrackColor(int track);

  protected:
    virtual void ProcessButtonMask(unsigned short mask, bool pressed) = 0;

    // to remove once everything got to viewdata

    inline void updateData(unsigned char *c, int offset, unsigned char limit,
                           bool wrap) {
        int v = *c;
        if (v == 0xFF) { // Uninitiaized data
            v = 0;
        }
        v += offset;
        if (v < 0)
            v = (wrap ? (limit + 1 + v) : 0);
        if (v > limit)
            v = (wrap ? v - (limit + 1) : limit);
        *c = v;
    }

    GUIPoint GetAnchor();
    GUIPoint GetTitlePosition();

    void drawMap();
    void drawNotes(int x0 = -1, int dx = 3) ; // trk2als: x0/dx de la grilla de la Song
    // trk2als: pinceles compartidos (como los mockups). Barra superior: el set,
    // las pestañas SES CLIP INST MIX (tab = la activa; -1 ninguna), el
    // contexto de la vista y a la derecha tempo y reproducción. Devuelve false
    // si la pantalla no dibuja formas (entonces la vista pone su título de antes)
    enum { TAB_SES = 0, TAB_CLIP, TAB_INST, TAB_MIX, TAB_FX };   // (TAB_FX: el 4º lugar dice FX; en la mixer, MIX)
    bool drawTopBar(int tab, const char *context);
    // Barra de ayuda abajo: "A:poner nota;B+<>:página" (tecla:acción, separados por ';')
    bool drawHelpBar(const char *items);
    // trk2als: el tema puede teñir del color de la pista los fondos de las
    // ondas y lo elegido (COLORTINT, en %; 0 = sin teñir). Tint() lo aplica
    static int ColorTint();
    GUIColor Tint(GUIColor base, int track, int mult = 1);
    // trk2als: más del tema: un color "RRGGBB" (false si el tema no lo trae);
    // OUTLINE: notas y tarjetas con borde de tinta
    static bool Outline();
    // trk2als: un panel oscuro (la onda del sinte como en Wavetable): mientras
    // está puesto, el fondo y la tinta son los del panel
    static bool panelOn_;
    static GUIColor panelBg_, panelFg_;
public:
    // trk2als: los atajos de la pantalla ("A:nota;X:largo"); ya no van en una
    // barra fija: se muestran en un recuadro si uno se queda quieto
    const std::string &GetHelpItems() { return helpItems_; }
    static std::string projectName_;   // lo pone la Song al abrir el proyecto
protected:
    std::string helpItems_;
    // al cambiar play/stop o el tempo se repinta sola (desde drawNotes)
    void refreshTopBar();
    int topTab_;
    std::string topCtx_;
    bool topRunning_;
    int topLinks_;      // trk2als: cuántos links se dibujaron (-1 apagado)
    int topTempo_;
    int topCtxRoom_, topCtxLen_, topMarq_;   // trk2als: la marquesina del contexto
    std::string topCtxIdle_;   // trk2als: lo que sale en vez del contexto al quedarse quieto
    bool topIdleShown_;
    int marqueeOffset(int len, int delay = 1500);
public:
    static unsigned long lastInputMs_;   // trk2als: el último botón (para la marquesina)
    // trk2als: las pre-escuchas (al poner notas, al mover el sinte, el
    // navegador...): L2 las prende y apaga; se recuerda (chancho6/preescucha.txt)
    static bool AuditionOn();
    static void SetAuditionOn(bool on);
protected:
    int topHeld_[12];   // trk2als: el pianito como se dibujó
public:
    void RefreshTopBar() { refreshTopBar(); }   // trk2als: al llegar notas del teclado MIDI
protected:
    void drawVUMeter(uint8_t leftBars, uint8_t rightBars, GUIPoint pos,
                     GUITextProperties props, int vuIndex,
                     bool forceRedraw = false);

  public: // temp hack for modl windo constructors
    GUIWindow &w_;
    ViewData *viewData_;

  protected:
    ViewMode viewMode_;
    bool isDirty_; // .Do we need to redraw screeen
    ViewType viewType_;
    bool hasFocus_;
    uint8_t prevLeftVU_[8]; // inertia tracking for VU (8 channels)
    uint8_t prevRightVU_[8];

  protected:   // trk2als: la Session muestra el aviso abajo
    uint32_t notificationTime_;
    uint16_t NOTIFICATION_TIMEOUT;
    std::string displayNotification_;
    bool noticePending_;
  private:
    unsigned short mask_;
    bool locked_;
    int notiDistY_;
    static bool initPrivate_;
    ModalView *modalView_;
    ModalViewCallback modalViewCallback_;

  public:
    static int margin_;
    static int songRowCount_;
    static bool miniLayout_;
    static int altRowNumber_;
};

#endif
