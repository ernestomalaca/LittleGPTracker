#ifndef _PRESET_SAVE_DIALOG_H_
#define _PRESET_SAVE_DIALOG_H_

#include "Application/Views/BaseClasses/ModalView.h"
#include <string>
#include <vector>

// trk2als: guardar un preset (Select + A en el instrumento), con renglones
// como el embudo: etiqueta, carpeta (o una nueva), el nombre y si lleva los
// FX y los envíos de la pista. Nunca pisa: el nombre sale "Algo-1", "-2"...
// Lo que se elige vive en PresetSaveState (lo guarda quien lo abre, para
// volver después de escribir un nombre).
// GetReturnCode(): 1 guardar, 0 cancelar, 2 escribir el nombre,
// 3 nueva carpeta (en la carpeta elegida)
struct PresetSaveState {
	enum { M_SAVE, M_MOVE, M_TAG } ;
	int mode ;           // guardar, mover (solo la carpeta) o etiqueta (solo la etiqueta)
	std::string what ;   // al mover o etiquetar: qué (para el título)
	int kind ;
	bool tagsOn ;
	int tag ;
	std::vector<std::string> folders ;   // rutas de presets ("Sintes", "Sintes/Cumbia")
	int folder ;                         // == folders.size(): "+ Nueva carpeta"
	std::string root ;                   // la categoría (se quita al mostrar las carpetas)
	std::string base ;                   // de dónde sale el nombre
	std::string name ;
	bool nameEdited ;
	bool fx, sends, fxAvail, sendsAvail ;
	std::string fxText, sendText ;
	int row ;
	PresetSaveState() : mode(M_SAVE), kind(0), tagsOn(true), tag(7), folder(0), nameEdited(false),
	                    fx(true), sends(true), fxAvail(false), sendsAvail(false), row(0) {}
	std::string Folder() const { return folder >= 0 && folder < (int)folders.size() ? folders[folder] : std::string() ; }
	void Rename() ;   // el nombre libre en la carpeta elegida (si no se escribió a mano)
} ;

class PresetSaveDialog : public ModalView {
public:
	PresetSaveDialog(View &view, PresetSaveState *st) ;
	virtual ~PresetSaveDialog() {}
	virtual void DrawView() ;
	virtual void OnPlayerUpdate(PlayerEventType, unsigned int) {}
	virtual void OnFocus() {}
	virtual void ProcessButtonMask(unsigned short mask, bool pressed) ;
	virtual bool UsesShapes() { return true ; }
private:
	enum { R_TAG, R_FOLDER, R_NAME, R_FX, R_SEND } ;
	void rows(std::vector<int> &out) ;
	int chips(int y, const std::vector<std::string> &labels, int sel, bool focus, int maxLines) ;
	PresetSaveState *st_ ;
} ;

#endif
