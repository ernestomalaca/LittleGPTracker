#include "PresetSaveDialog.h"
#include "Application/Instruments/InstrumentPresets.h"
#include "Application/Utils/Latin1.h"
#include <stdio.h>
#include <string.h>

void PresetSaveState::Rename() {
	if (!nameEdited) name = InstrumentPresets::CustomName(Folder(), base) ;
}

PresetSaveDialog::PresetSaveDialog(View &view, PresetSaveState *st) : ModalView(view), st_(st) {
	std::vector<int> r ;
	rows(r) ;
	if (st_->row >= (int)r.size()) st_->row = 0 ;
}

void PresetSaveDialog::rows(std::vector<int> &out) {
	out.clear() ;
	if (st_->mode == PresetSaveState::M_TAG) { out.push_back(R_TAG) ; return ; }
	if (st_->mode == PresetSaveState::M_MOVE) { out.push_back(R_FOLDER) ; return ; }
	if (st_->tagsOn) out.push_back(R_TAG) ;
	out.push_back(R_FOLDER) ;
	out.push_back(R_NAME) ;
	if (st_->fxAvail) out.push_back(R_FX) ;
	if (st_->sendsAvail) out.push_back(R_SEND) ;
}

void PresetSaveDialog::ProcessButtonMask(unsigned short mask, bool pressed) {
	if (!pressed) return ;
	std::vector<int> r ;
	rows(r) ;
	int row = r[st_->row < (int)r.size() ? st_->row : 0] ;
	int nf = (int)st_->folders.size() + 1 ;   // (con "+ Nueva carpeta")
	switch (mask) {
	case EPBM_UP: if (st_->row > 0) st_->row-- ; isDirty_ = true ; return ;
	case EPBM_DOWN: if (st_->row + 1 < (int)r.size()) st_->row++ ; isDirty_ = true ; return ;
	case EPBM_LEFT: case EPBM_RIGHT: {
		int d = mask == EPBM_RIGHT ? 1 : -1 ;
		if (row == R_TAG) st_->tag = (st_->tag + d + InstrumentPresets::TAG_COUNT) % InstrumentPresets::TAG_COUNT ;
		else if (row == R_FOLDER) { st_->folder = (st_->folder + d + nf) % nf ; if (st_->folder < nf - 1) st_->Rename() ; }
		else if (row == R_FX) st_->fx = !st_->fx ;
		else if (row == R_SEND) st_->sends = !st_->sends ;
		isDirty_ = true ;
		return ;
	}
	case EPBM_X: if (st_->mode == PresetSaveState::M_SAVE) EndModal(2) ; return ;   // escribir el nombre
	case EPBM_A:
		if (row == R_FX) { st_->fx = !st_->fx ; isDirty_ = true ; return ; }
		if (row == R_SEND) { st_->sends = !st_->sends ; isDirty_ = true ; return ; }
		if (row == R_FOLDER && st_->folder == nf - 1) { EndModal(3) ; return ; }
		EndModal(1) ;
		return ;
	case EPBM_START: if (st_->folder < nf - 1) EndModal(1) ; return ;
	case EPBM_B: case EPBM_Y: EndModal(0) ; return ;
	}
}

// una fila de fichas que se acomoda en renglones (a lo más maxLines, los
// del elegido); devuelve dónde sigue
int PresetSaveDialog::chips(int y, const std::vector<std::string> &labels, int sel, bool focus, int maxLines) {
	GUIColor bg = ColorOf(CD_BACKGROUND), fg = ColorOf(CD_NORMAL), acc = ColorOf(CD_HILITE2) ;
	const int L = 32, R = 8 + 624 - 24 ;
	std::vector<int> lx, ln ;
	int x = L, line = 0 ;
	for (size_t i = 0; i < labels.size(); i++) {
		int w = 16 * TextLen(labels[i]) + 24 ;
		if (x + w > R && x > L) { x = L ; line++ ; }
		lx.push_back(x) ; ln.push_back(line) ;
		x += w + 8 ;
	}
	int lines = line + 1 ;
	int first = 0 ;
	if (lines > maxLines && sel >= 0 && sel < (int)ln.size()) {
		first = ln[sel] - maxLines / 2 ;
		if (first < 0) first = 0 ;
		if (first > lines - maxLines) first = lines - maxLines ;
	}
	for (size_t i = 0; i < labels.size(); i++) {
		if (ln[i] < first || ln[i] >= first + maxLines) continue ;
		int w = 16 * TextLen(labels[i]) + 24 ;
		int cy = y + (ln[i] - first) * 38 ;
		bool chosen = (int)i == sel ;
		GUIColor b0 = chosen ? (focus ? fg : Mix(bg, acc, 55)) : Mix(bg, fg, focus ? 14 : 7) ;
		GUIColor t0 = chosen ? (focus ? bg : fg) : (focus ? fg : Mix(bg, fg, 45)) ;
		FillRect(lx[i], cy, w, 30, b0, 14) ;
		DrawText(lx[i] + 12, cy + 7, labels[i].c_str(), t0, 1) ;
	}
	if (lines > maxLines) {   // (hay más: unas flechitas)
		GUIColor dim = Mix(bg, fg, 45) ;
		if (first > 0) DrawText(14, y + 7, "^", dim, 1) ;
		if (first + maxLines < lines) DrawText(14, y + (maxLines - 1) * 38 + 7, "v", dim, 1) ;
	}
	return y + (lines < maxLines ? lines : maxLines) * 38 ;
}

void PresetSaveDialog::DrawView() {
	const int PX = 8, PY = 8, PW = 624, PH = 464 ;
	DrawPanel(PX, PY, PW, PH) ;
	GUIColor bg = ColorOf(CD_BACKGROUND), fg = ColorOf(CD_NORMAL) ;
	GUIColor acc = ColorOf(CD_HILITE2), dim = Mix(bg, fg, 50), card = Mix(bg, fg, 10), yel = ColorOf(CD_HILITE1) ;
	std::string title = st_->mode == PresetSaveState::M_MOVE ? "MOVER  " + st_->what :
	                    st_->mode == PresetSaveState::M_TAG ? "ETIQUETA  " + st_->what :
	                    std::string("GUARDAR  ") + InstrumentPresets::KindFolder(st_->kind) ;
	if (TextLen(title) > 34) title = title.substr(0, 33) + ".." ;
	DrawText(32, 22, title.c_str(), acc, 1) ;
	std::vector<int> r ;
	rows(r) ;
	int y = 58 ;
	for (size_t i = 0; i < r.size(); i++) {
		bool focus = (int)i == st_->row ;
		if (focus) FillRect(PX + 6, y - 4, 6, r[i] == R_NAME ? 56 : 38, acc, 3) ;   // (el renglón de ahora)
		if (r[i] == R_TAG) {
			std::vector<std::string> l ;
			for (int t = 0; t < InstrumentPresets::TAG_COUNT; t++) l.push_back(InstrumentPresets::TagName(t)) ;
			y = chips(y, l, st_->tag, focus, 2) + 6 ;
		} else if (r[i] == R_FOLDER) {
			std::vector<std::string> l ;
			const std::string &root = st_->root ;
			for (size_t k = 0; k < st_->folders.size(); k++) {
				const std::string &f = st_->folders[k] ;
				bool in = !root.empty() && f.size() > root.size() && f.compare(0, root.size() + 1, root + "/") == 0 ;
				l.push_back(in ? f.substr(root.size() + 1) : f) ;   // (sin la categoría)
			}
			l.push_back("+ Nueva carpeta") ;
			y = chips(y, l, st_->folder, focus, 3) + 10 ;
		} else if (r[i] == R_NAME) {
			FillRect(32, y, PW - 48, 50, card, 8) ;
			if (focus) FrameRect(32, y, PW - 48, 50, acc, 8, 2) ;
			std::string n = st_->name ;
			int room = (PW - 48 - 24 - 140) / 32 ;
			if (TextLen(n) > room) n = n.substr(0, room - 1) + ".." ;
			DrawText(46, y + 9, n.c_str(), fg, 2) ;
			int bx = 46 + 32 * TextLen(n) + 14 ;   // la marca: lo guardó el usuario
			FillRect(bx, y + 13, 120, 26, yel, 13) ;
			DrawText(bx + 12, y + 18, "CUSTOM", bg, 1) ;
			y += 66 ;
		} else {
			bool on = r[i] == R_FX ? st_->fx : st_->sends ;
			FillRect(32, y + 2, 26, 26, on ? acc : Mix(bg, fg, 18), 6) ;
			if (on) DrawText(37, y + 7, "x", bg, 1) ;
			const char *lab = r[i] == R_FX ? "con sus FX" : "con sus envíos" ;
			DrawText(72, y + 7, lab, focus ? fg : Mix(bg, fg, 75), 1) ;
			const std::string &d = r[i] == R_FX ? st_->fxText : st_->sendText ;
			DrawText(72 + 16 * TextLen(lab) + 16, y + 7, d.c_str(), dim, 1) ;
			y += 42 ;
		}
	}
	// el pie
	const int BY = PY + PH - 40 ;
	bool save = st_->mode == PresetSaveState::M_SAVE ;
	DrawText(32, BY + 9, save ? "<> elige   X nombre" : "<> elige   B no", dim, 1) ;
	const char *ok = save ? "A guarda" : st_->mode == PresetSaveState::M_MOVE ? "A mueve aquí" : "A listo" ;
	DrawText(PX + PW - 24 - 16 * TextLen(ok), BY + 9, ok, acc, 1) ;
}
