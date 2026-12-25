#ifndef _MIXER_VIEW_H_
#define _MIXER_VIEW_H_

#include "BaseClasses/View.h"
#include "ViewData.h"

#include <string>
#include <vector>
#include "Application/Model/Clip.h"
class SampleInstrument ;
class MixerView: public View {
public:
	MixerView(GUIWindow &w,ViewData *viewData) ;
	~MixerView() ;
	virtual void ProcessButtonMask(unsigned short mask,bool pressed) ;
	virtual void DrawView() ;
	virtual void OnPlayerUpdate(PlayerEventType ,unsigned int tick=0) ;
    virtual void AnimationUpdate();
    virtual void OnFocus() ;
    void StickClick(int p) ;   // trk2als: el clic de una palanca: mapear el envío donde estás
    static bool surfCursorHidden_ ;   // trk2als: quien navega desde el Mikro esconde el cursor (la cruceta lo regresa)
protected:
    int mapState_, mapAxis_ ;  // trk2als: 0 nada, 1 esperando la palanca, 2 confirmar
    void stickMapLine(std::string &name, std::string &line) ;
    SampleInstrument *stickTarget() ;
	void processNormalButtonMask(unsigned int mask) ;
    void processSelectionButtonMask(unsigned int mask) ;
	void onStart() ;
	void onStop() ;
	void updateCursor(int dx,int dy)  ;
    void toggleMute();
    void toggleSolo();
    void unMuteAll();

private:
	const char *song_ ;
    int soloChannel_;
    int mixerRow_; // 0=bus, 1=volume, 2=hpf, 3=lpf

    struct {                      // .Clipboard structure
        bool active_ ;            // .If currently making a selection
        unsigned char *data_ ;    // .Null if clipboard empty
        int x_ ;                  // .Current selection positions
        int y_ ;                  // .
        int offset_ ;             // .
        int width_ ;              // .Size of selection
        int height_ ;             // .
    } clipboard_;

    int saveX_;
    int saveY_ ;
	int saveOffset_ ;
	bool invertBatt_ ;
    ViewType previousViewType_; // Track which view we came from for easy
                                // navigation back
    void updateVu();
    void drawStrips();          // trk2als: la mixer con figuras: una tira por pista (solo volumen)
    float vuL_[9], vuR_[9];
    int vuShown_[18];           // lo que se pintó (para no repintar de más)
    unsigned long lastVu_;
    bool backToMaster_;         // trk2als: se fue a los FX del master: al volver, el cursor en él
    int masterPrevCol_;         // trk2als: la pista donde estabas antes de ir al master (L regresa)
    bool masterOn_;             // con todas las pistas ocupadas: el master encima de la última (R / L)
    int tapKey_;
    unsigned short gesture_;
    int fxRow_;                 // trk2als: 0 = FX 1, 1 = FX 2, 2 = envío al ECO, 3 = a la REVERB, 4 = el volumen
    enum { ROW_FX1 = 0, ROW_FX2, ROW_ECO, ROW_REV, ROW_VOL };
    bool sendRow() { return fxRow_ == ROW_ECO || fxRow_ == ROW_REV; }
    int fxCol();                // la cadena de efectos donde está el cursor (0..7, 8 = master; -1 nada)
    void fxToggleOff();
    void fxDelete();
    void fxOpen();
    bool sendCurveDelete(int col, int w);
    void drawMeter(int x, int top, int ht, int vl, int vr, GUIColor slot, bool clip = false);
    void drawFxSlot(int x, int y, int w, int h, int chain, int slot, GUIColor bgc);
    // trk2als: deshacer / rehacer de la mixer (efectos, envíos y volúmenes)
    struct MixSnap {
        unsigned char type[9][2], off[9][2];
        short par[9][2][6];
        unsigned char send[2][8], vol[8];
        std::vector<std::pair<int, std::vector<AutoLane> > > lanes;   // las curvas que se borraron con un efecto
        bool sameMix(const MixSnap &o) const;
    };
    std::vector<MixSnap> undo_, redo_;
    MixSnap aSnap_;             // al apretar A: cómo estaba (al soltar, si cambió, es un paso)
    bool aSnapOn_;
    void takeSnap(MixSnap &s);
    void putSnap(const MixSnap &s);
    void pushUndo(const MixSnap &s);
public:
    virtual bool Undo(bool redo);
    // trk2als: la estrella graba lo que se mueve en la mixer (envíos y volumen)
    // en el clip que suena; Select + estrella captura lo último que se movió
    void ToggleAutoRec();
    const char *Capture();
    unsigned long LastMoveMs() { return lastMoveMs_; }
private:
    unsigned int rowParam();    // la curva del renglón (envío o volumen); 0 si no lleva
    int rowValue(int col);      // lo que vale ahora (sin curva)
    int laneIdNow(int ch);      // las curvas del clip que suena en la pista (-1 nada)
    void moveTick();            // A sostenida: grabar o anotar para capturar
    void moveEnd();
    bool openCurve();           // A + L / Select + A: la curva en el clip
    int curveCell(int col);     // el clip de la pista para las curvas: el que suena, o el del cursor, o el primero
    int curveLaneId(int col);   // el mismo, como id de curvas (los loops de audio van aparte)
    bool laneValue(int col, unsigned int id, int &v);   // detenido: lo que marca la curva al empezar
    bool touching_, capping_;
    int touchCh_, touchClip_, touchLast_, touchBase_;
    unsigned int touchId_;
    AutoLane touchOld_;
    bool touchHadOld_;
    struct CapSeg { int ch, clip; unsigned int id; int base; std::vector<AutoPoint> pts; };
    CapSeg cap_, lastCap_;
    bool hasCap_;
    int capLast_;
    unsigned long lastMoveMs_;
    int stripCols();            // cuántas columnas (las de la Session)
    bool masterShown();         // el master a la vista (última columna libre, o encima con R)
    void editSend(unsigned short mask);    // el gesto de mute / solo ya hecho (no se repite al sostener)
    void DrawVuBars();          // Draw VU bars - called from both DrawView and
                                // AnimationUpdate
    int vuBarHeightsL_[9];  // Left channel smoothed bar heights with slew rate decay (8 channels + 1 master)
    int vuBarHeightsR_[9];  // Right channel smoothed bar heights with slew rate decay (8 channels + 1 master)
};
#endif
