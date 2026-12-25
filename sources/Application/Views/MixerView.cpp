#include "Application/Mixer/InsertFx.h"
#include "MixerView.h"
#include "System/Console/Trace.h"
#include "Application/Mixer/SendBus.h"
#include "Application/Mixer/MixerService.h"
#include "Application/Model/Mixer.h"
#include "Application/Player/Player.h"
#include "Application/Utils/char.h"
#include "UIController.h"
#include "VuMeterUtil.h"
#include <iostream>
#include <sstream>
#include <string>
#include "Services/Audio/AudioOutDriver.h"
#include "Application/Model/Config.h"
#include "Application/Instruments/SampleInstrument.h"
#include "Application/Instruments/Sticks.h"
#include "Application/Views/InstrumentView.h"
#include "Application/Surfaces/ControlSurface.h"
#include <stdlib.h>
#include <stdio.h>

// trk2als: carga del audio (pico del último segundo) y su estimado en la
// consola de referencia: CONSOLEFACTOR en config.xml (cuántas veces más lenta
// es, 9 para la RG353V contra una Mac con Apple Silicon)
static int loadShown = -1;   // la carga que se pintó en la mixer
static void loadText(char *out) {
    static int factor = -1;
    if (factor < 0) {
        const char *v = Config::GetInstance()->GetValue("CONSOLEFACTOR");
        factor = v ? atoi(v) : 9;
        if (factor < 1) factor = 1;
    }
    int now, peak;
    GetAudioLoad(now, peak);
    int est = peak * factor;
    if (est > 999) est = 999;
    (void)peak;   // solo cabe el estimado de la consola (5 caracteres)
    sprintf(out, "rg%3d", est > 999 ? 999 : est);
}

MixerView::MixerView(GUIWindow &w,ViewData *viewData):View(w,viewData) {
	clipboard_.active_=false ;
	clipboard_.data_=0 ;
	invertBatt_=false;
    soloChannel_ = -1;
    mixerRow_ = 1; // start on volume row
    for (int i = 0; i < 9; i++) vuL_[i] = vuR_[i] = 0;
    for (int i = 0; i < 18; i++) vuShown_[i] = 0;
    lastVu_ = 0; masterOn_ = false; tapKey_ = 0; gesture_ = 0; fxRow_ = ROW_VOL; aSnapOn_ = false; masterPrevCol_ = -1; backToMaster_ = false;
    touching_ = capping_ = hasCap_ = false; touchCh_ = touchClip_ = touchLast_ = touchBase_ = capLast_ = -1; touchId_ = 0; touchHadOld_ = false; lastMoveMs_ = 0; mapState_ = 0; mapAxis_ = -1;
    previousViewType_ = VT_SONG; // Default to SongView
    for (int i = 0; i < 9; i++) {
        vuBarHeightsL_[i] = 0;
        vuBarHeightsR_[i] = 0;
    }
}

MixerView::~MixerView() {}

void MixerView::onStart() {
	Player *player=Player::GetInstance() ;
	unsigned char from=viewData_->songX_ ;
	unsigned char to=from ;
	//if (clipboard_.active_) {
	//	GUIRect r=getSelectionRect();
	//	from=r.Left() ;
	//	to=r.Right() ;
	//}
	player->OnStartButton(PM_SONG,from,false,to) ;
} ;

void MixerView::onStop() {
	Player *player=Player::GetInstance() ;
	unsigned char from=viewData_->songX_ ;
	unsigned char to=from ;
	player->OnStartButton(PM_SONG,from,true,to) ;
}

// Stay on the same column as SongView
void MixerView::OnFocus() {
    viewData_->mixerCol_ = viewData_->songX_;
    if (backToMaster_) {   // trk2als: de vuelta de los FX del master: en el master
        backToMaster_ = false;
        masterOn_ = true;
        viewData_->mixerCol_ = stripCols() - 1;
    }
}

void MixerView::updateCursor(int dx,int dy) {
    if (dy != 0) {
        // UP/DOWN cycles between rows 1, 2, 3
        if (dy < 0) {
            mixerRow_ = (mixerRow_ == 1) ? 3 : mixerRow_ - 1;
        } else {
            mixerRow_ = (mixerRow_ == 3) ? 1 : mixerRow_ + 1;
        }
		isDirty_ = true;
    }
    if (dx != 0) {
        // LEFT/RIGHT switches between channels (0-7 only, Master is
        // display-only)
        int x = viewData_->mixerCol_;
		x += dx;
		if (x < 0) x = 0;
		if (x > 7) x = 7;
		{   // trk2als: solo las columnas que hay (las de la Session)
			int tc = viewData_->project_->TrackCount();
			int n = tc > Project::MaxTracks() ? tc : Project::MaxTracks();
			if (x > n - 1) x = n - 1;
		}
		viewData_->mixerCol_ = x;
		isDirty_ = true;
	}
}

int MixerView::stripCols() {
    int tc = viewData_->project_->TrackCount();
    return tc > Project::MaxTracks() ? tc : Project::MaxTracks();
}

bool MixerView::masterShown() {
    return masterOn_ || !viewData_->project_->TrackExists(stripCols() - 1);
}

// trk2als: A + flechas en las filas de arriba. En una pista: cuánto manda
// (arriba / abajo de 5 en 5, a los lados de 1 en 1). En la columna del master:
// el efecto mismo. ECO: a los lados cada cuánto repite, arriba / abajo cuánto
// regresa. REVERB: arriba / abajo el tamaño, a los lados el brillo
void MixerView::editSend(unsigned short mask) {
    Mixer *m = Mixer::GetInstance();
    int col = viewData_->mixerCol_;
    int which = (fxRow_ == ROW_ECO) ? Mixer::SEND_ECO : Mixer::SEND_REV;
    int dv = (mask & EPBM_UP) ? 1 : (mask & EPBM_DOWN) ? -1 : 0;
    int dh = (mask & EPBM_RIGHT) ? 1 : (mask & EPBM_LEFT) ? -1 : 0;
    if (!dv && !dh) return;
    if (col == stripCols() - 1 && masterShown()) {
        if (fxRow_ == ROW_ECO) {
            if (dh) {
                int t = m->GetFx(Mixer::FX_ECO_TIME) + dh;
                if (t < 0) t = 0;
                if (t > SendBus::ECO_TIMES - 1) t = SendBus::ECO_TIMES - 1;
                m->SetFx(Mixer::FX_ECO_TIME, t);
            }
            if (dv) {
                int b = m->GetFx(Mixer::FX_ECO_BACK) + dv * 5;
                m->SetFx(Mixer::FX_ECO_BACK, b < 0 ? 0 : b > 100 ? 100 : b);
            }
        } else {
            if (dv) {
                int z = m->GetFx(Mixer::FX_REV_SIZE) + dv * 5;
                m->SetFx(Mixer::FX_REV_SIZE, z < 0 ? 0 : z > 100 ? 100 : z);
            }
            if (dh) {
                int t = m->GetFx(Mixer::FX_REV_TONE) + dh * 5;
                m->SetFx(Mixer::FX_REV_TONE, t < 0 ? 0 : t > 100 ? 100 : t);
            }
        }
    } else if (viewData_->project_->TrackExists(col)) {
        m->SetSend(which, col, m->GetSend(which, col) + dv * 5 + dh);
    }
    isDirty_ = true;
}

void MixerView::toggleMute() {
    int col = viewData_->mixerCol_;
    UIController::GetInstance()->ToggleMute(col, col);
    isDirty_ = true;
};

void MixerView::toggleSolo() {
	int col=viewData_->mixerCol_ ;
	bool entering=(soloChannel_!=col) ;
	UIController::GetInstance()->SwitchSoloMode(col,col,entering) ;
    soloChannel_ = entering ? col : -1;
    isDirty_ = true;
}

void MixerView::unMuteAll() {
    UIController *controller = UIController::GetInstance();
    controller->UnMuteAll();
    isDirty_ = true;
}

bool MixerView::surfCursorHidden_ = false;

void MixerView::ProcessButtonMask(unsigned short mask, bool pressed) {
    if (pressed) surfCursorHidden_ = false;   // (la cruceta: el cursor regresa)
    // trk2als: mapear un envío a una palanca: A lo deja, B lo deshace
    if (mapState_) {
        if (!pressed) return;
        if (mask & EPBM_B) { mapState_ = 0; chanchoStickPaused = false; isDirty_ = true; }
        else if (mask == EPBM_A && mapState_ == 2) {
            SampleInstrument *si = stickTarget();
            if (si) InstrumentView::StickAddMap(*this, si, mapAxis_, fxRow_ == ROW_ECO ? SIP_P_SEND0 : SIP_P_SEND1, 0, 100);
            mapState_ = 0; chanchoStickPaused = false; isDirty_ = true;
        }
        return;
    }
    if (SupportsShapes() && !View::miniLayout_) {
        // trk2als: R sola (tocar y soltar): el master encima de la última
        // pista; L sola: de vuelta. Y al soltar una tecla no se hace nada más
        unsigned short p = View::physMask_;
        if (!(p & EPBM_B)) gesture_ = 0;
        // trk2als: lo que se hace con A sostenida (envíos, volumen, borrar)
        // es un paso de deshacer: la foto al apretar A, y al soltarla si cambió
        if (pressed && (p & EPBM_A) && !aSnapOn_) { takeSnap(aSnap_); aSnapOn_ = true; }
        if (!(p & EPBM_A) && (touching_ || capping_)) moveEnd();
        if (!(p & EPBM_A) && aSnapOn_) {
            aSnapOn_ = false;
            MixSnap now;
            takeSnap(now);
            if (!now.sameMix(aSnap_)) pushUndo(aSnap_);
        }
        if (pressed) tapKey_ = (p == EPBM_R || p == EPBM_L) ? p : 0;
        else {
            if (p == 0 && tapKey_) {
                // trk2als: R: el master a la vista y el cursor en él (sus FX,
                // su ECO y su REV); L: de vuelta a la pista donde estabas
                if (tapKey_ == EPBM_R) {
                    int last = stripCols() - 1;
                    if (viewData_->mixerCol_ != last || !masterShown()) masterPrevCol_ = viewData_->mixerCol_;
                    masterOn_ = true;
                    viewData_->mixerCol_ = last;
                } else {
                    masterOn_ = false;
                    if (masterPrevCol_ >= 0) { viewData_->mixerCol_ = masterPrevCol_; masterPrevCol_ = -1; }
                }
                isDirty_ = true;
            }
            if (p == 0) tapKey_ = 0;
            return;
        }
        // trk2als: A + L (como en el instrumento) o Select + A: la curva de
        // ese renglón en el clip que suena
        if ((p == (EPBM_A | EPBM_L) || p == (EPBM_SELECT | EPBM_A)) && fxRow_ == ROW_VOL && viewData_->mixerCol_ == stripCols() - 1 && masterShown()) return;   // (el master no lleva curva)
        if (p == (EPBM_A | EPBM_L) || p == (EPBM_SELECT | EPBM_A)) {
            aSnapOn_ = false;
            if (touching_ || capping_) moveEnd();
            openCurve();
            return;
        }
        // trk2als: en FX 1 / FX 2: B + Select apaga / prende el efecto (el
        // gesto de mutear, como en sus tarjetas), B + A lo borra, A lo abre
        if (fxRow_ == ROW_FX1 || fxRow_ == ROW_FX2) {
            if (p == (EPBM_B | EPBM_SELECT)) {
                if (gesture_ != p) { gesture_ = p; fxToggleOff(); }
                return;
            }
            if ((mask & EPBM_B) && (mask & EPBM_A)) { aSnapOn_ = false; fxDelete(); return; }
            if (mask == EPBM_A) { aSnapOn_ = false; fxOpen(); return; }
            if (mask & EPBM_A) return;   // (A + flechas: nada aquí)
        }
        // trk2als: el fader del master: el volumen del proyecto (el mismo de
        // Proyecto > Volumen). A + arriba / abajo de 1 dB en 1 dB, A + lados
        // fino, B + A a 0 dB. Sin mute ni solo (el master no se mutea)
        if (fxRow_ == ROW_VOL && viewData_->mixerCol_ == stripCols() - 1 && masterShown()) {
            Variable *mv = viewData_->project_->FindVariable(VAR_MASTERVOL);
            if (mv && (mask & EPBM_B) && (mask & EPBM_A)) { mv->SetInt(100); isDirty_ = true; return; }
            if (mv && (mask & EPBM_A) && (mask & (EPBM_UP | EPBM_DOWN | EPBM_LEFT | EPBM_RIGHT))) {
                int v = mv->GetInt(), nv = v;
                if (mask & (EPBM_UP | EPBM_DOWN)) {   // (la ganancia es (v/100)^4: 80·log10 dB)
                    float db = floorf(80.0f * log10f(v / 100.0f) + 0.5f) + ((mask & EPBM_UP) ? 1.0f : -1.0f);
                    nv = int(100.0f * powf(10.0f, db / 80.0f) + 0.5f);
                    if ((mask & EPBM_UP) && nv <= v) nv = v + 1;
                    if ((mask & EPBM_DOWN) && nv >= v) nv = v - 1;
                } else nv = v + ((mask & EPBM_RIGHT) ? 1 : -1);
                if (nv < 10) nv = 10;
                if (nv > 100) nv = 100;
                if (nv != v) { mv->SetInt(nv); isDirty_ = true; }
                return;
            }
            if ((p & EPBM_B) && (p & (EPBM_SELECT | EPBM_START))) return;
        }
        // mute y solo como en la Session (el gesto de LSDJ): B + Select mutea
        // la pista elegida, B + Start la deja sola; B sola quita lo que haya
        if (p == (EPBM_B | EPBM_SELECT) || p == (EPBM_B | EPBM_START)) {
            if (gesture_ != p) {
                gesture_ = p;
                if (p & EPBM_SELECT) toggleMute(); else toggleSolo();
            }
            return;
        }
        if (p == EPBM_B) {
            bool any = soloChannel_ >= 0;
            for (int i = 0; i < SONG_CHANNEL_COUNT && !any; i++) any = Player::GetInstance()->IsChannelMuted(i);
            if (any) { unMuteAll(); soloChannel_ = -1; }
            return;
        }
        // (los atajos de LGPT con R ya no van aquí; con flechas sí pasa: es
        // cambiar de pantalla)
        if ((mask & (EPBM_R | EPBM_L)) && !(mask & (EPBM_UP | EPBM_DOWN | EPBM_LEFT | EPBM_RIGHT))) return;
        // las filas de los envíos: A + flechas (B + A: lo deja en cero)
        if (sendRow() && !(mask & (EPBM_R | EPBM_L))) {
            if ((mask & EPBM_B) && (mask & EPBM_A)) {
                int col = viewData_->mixerCol_;
                // trk2als: con una curva sonando, B + A borra la curva (del
                // clip que suena); sin curva, el envío a cero como siempre
                if (!(col == stripCols() - 1 && masterShown()) && !sendCurveDelete(col, fxRow_ == ROW_ECO ? 0 : 1))
                    Mixer::GetInstance()->SetSend(fxRow_ == ROW_ECO ? Mixer::SEND_ECO : Mixer::SEND_REV, col, 0);
                isDirty_ = true;
                return;
            }
            if (mask & EPBM_A) { editSend(mask); return; }
        }
    }

    if (clipboard_.active_) {
		viewMode_=VM_SELECTION ;
	} ;
	// Process selection related keys

    if (viewMode_ == VM_SELECTION) {
        if (clipboard_.active_==false) {
            clipboard_.active_=true ;
            clipboard_.x_ = viewData_->songX_;
            clipboard_.y_=viewData_->songY_ ;
            clipboard_.offset_=viewData_->songOffset_ ;
			saveX_=clipboard_.x_ ;
			saveY_=clipboard_.y_ ;
			saveOffset_=clipboard_.offset_ ;
        }
        processSelectionButtonMask(mask) ;
    } else {

        // Switch back to normal mode

        viewMode_=VM_NORMAL ;
        processNormalButtonMask(mask);
    }
};

/******************************************************
 processNormalButtonMask:
        process button mask in the case there is no
        selection active
 ******************************************************/

void MixerView::processNormalButtonMask(unsigned int mask) {

    // R Modifier
    if (mask & EPBM_R) {
        if (mask & EPBM_B) {
            toggleMute();
        } else if (mask & EPBM_A) {
            toggleSolo();
        } else if (mask & EPBM_L) {
            unMuteAll();
        } else if (mask & EPBM_UP) {
            // R + UP = go back to previous view
            ViewEvent ve(VET_SWITCH_VIEW, &previousViewType_);
            // Go back to the same column as in MixerView
            viewData_->songX_ = viewData_->mixerCol_;
            SetChanged();
            NotifyObservers(&ve);
        } else if (mask & EPBM_RIGHT) {
            // trk2als: las tablas de LGPT ya no tienen puerta
        } else if (mask & EPBM_START) {
            onStop();
        }
    } else if (mask & EPBM_B) {
        if (mask & EPBM_A) {
            // B + A = cut: reset volume to full
            Mixer::GetInstance()->SetChannelVolume(viewData_->mixerCol_, 0xFF);
            isDirty_ = true;
        }
    } else if (mask & EPBM_A) {
        if (mixerRow_ == 3) {
            // On LPF row: A+Up/Down = coarse ×2/÷2, A+Left/Right = fine
            // ±10Hz A alone (no direction) = toggle off/1000Hz
            Mixer *m = Mixer::GetInstance();
            int col = viewData_->mixerCol_;
            unsigned short freq = m->GetChannelLPF(col);
            unsigned short newFreq = freq;
            if (mask & EPBM_UP) {
                if (freq == 0)
                    newFreq = 20;
                else {
                    unsigned short step = freq / 10 < 1 ? 1 : freq / 10;
                    newFreq =
                        (unsigned short)(freq + step > 20000 ? 0
                                                                : freq + step);
                }
            } else if (mask & EPBM_DOWN) {
                if (freq == 0)
                    newFreq = 20000;
                else {
                    unsigned short step = freq / 10 < 1 ? 1 : freq / 10;
                    newFreq = (freq <= step)
                                    ? 0
                                    : (unsigned short)(freq - step < 20
                                                            ? 0
                                                            : freq - step);
                }
            } else if (mask & EPBM_RIGHT) {
                if (freq == 0)
                    newFreq = 20;
                else
                    newFreq =
                        (unsigned short)(freq + 10 > 20000 ? 0 : freq + 10);
            } else if (mask & EPBM_LEFT) {
                if (freq == 0)
                    newFreq = 20000;
                else
                    newFreq =
                        (freq <= 10)
                            ? 0
                            : (unsigned short)(freq - 10 < 20 ? 0
                                                                : freq - 10);
            }
            if (newFreq != freq) {
                m->SetChannelLPF(col, newFreq);
                isDirty_ = true;
            }
            // show notification
            if (newFreq == 0) {
                SetNotification("       Low Pass Filter: OFF");
            } else {
                char notifBuf[40];
                sprintf(notifBuf, "       Low Pass Filter: %dHz",
                        (int)newFreq);
                SetNotification(notifBuf);
            }
        } else if (mixerRow_ == 2) {
            // On HPF row: A+Right cycles forward, A+Left cycles backward
            if (mask & (EPBM_RIGHT | EPBM_LEFT)) {
                Mixer *m = Mixer::GetInstance();
                int col = viewData_->mixerCol_;
                int mode = m->GetChannelHPF(col);
                if (mask & EPBM_RIGHT) {
                    mode = (mode + 1) % 3;
                } else {
                    mode = (mode + 2) % 3;
                }
                m->SetChannelHPF(col, mode);
                isDirty_ = true;
                const char *modeStr = (mode == 0)   ? "OFF"
                                        : (mode == 1) ? "20Hz"
                                                    : "90Hz";
                std::string notif =
                    std::string("      High Pass Filter: ") + modeStr;
                SetNotification(notif.c_str());
            }
        } else if (mixerRow_ == 1) {
            // On volume row: A adjusts volume
            Mixer *mixer = Mixer::GetInstance();
            int col = viewData_->mixerCol_;
            int currentVol = mixer->GetChannelVolume(col);
            int newVol = currentVol;

            // Coarse adjustment (UP/DOWN)
            if (SupportsShapes() && !View::miniLayout_ && (mask & (EPBM_UP | EPBM_DOWN))) {
                // trk2als: con figuras se lee en dB: de 1 dB en 1 dB
                float db = (currentVol > 0) ? 20.0f * log10f(currentVol / 255.0f) : -49.0f;
                db = floorf(db + 0.5f) + ((mask & EPBM_UP) ? 1.0f : -1.0f);
                newVol = (db < -48.0f) ? 0 : int(255.0f * powf(10.0f, db / 20.0f) + 0.5f);
                if ((mask & EPBM_UP) && newVol <= currentVol) newVol = currentVol + 1;
                if ((mask & EPBM_DOWN) && newVol >= currentVol) newVol = currentVol - 1;
            } else {
            if (mask & EPBM_UP) {
                newVol = currentVol + 16;
            }
            if (mask & EPBM_DOWN) {
                newVol = currentVol - 16;
            }
            }

            // Fine adjustment (RIGHT/LEFT)
            if (mask & EPBM_RIGHT) {
                newVol = currentVol + 1;
            }
            if (mask & EPBM_LEFT) {
                newVol = currentVol - 1;
            }

            // Clamp to valid range (0-255)
            if (newVol < 0)
                newVol = 0;
            if (newVol > 255)
                newVol = 255;

            if (newVol != currentVol) {
                mixer->SetChannelVolume(col, newVol);
                isDirty_ = true;
            }
        }
    } else {
        // Normal cursor movement (no modifier)
		// This works everywhere, including Master channel
		bool strips = SupportsShapes() && !View::miniLayout_;   // trk2als: solo volúmenes: no hay filas
		if ((mask & EPBM_UP) && !strips)
			updateCursor(0, -1);
		if ((mask & EPBM_DOWN) && !strips)
			updateCursor(0, 1);
		// trk2als: arriba del volumen, los envíos: REVERB y, más arriba, ECO
		if ((mask & EPBM_UP) && strips && fxRow_ > 0) { fxRow_--; isDirty_ = true; }
		if ((mask & EPBM_DOWN) && strips && fxRow_ < ROW_VOL) { fxRow_++; isDirty_ = true; }
		if (mask & EPBM_LEFT)
			updateCursor(-1, 0);
		if (mask & EPBM_RIGHT)
			updateCursor(1, 0);

		if (mask & EPBM_START) {
			if (strips) {   // play / stop, como en las demás pantallas
				Player::GetInstance()->EditorStart(viewData_->songX_, viewData_->songY_ + viewData_->songOffset_);
				isDirty_ = true;
			} else onStart();
		}
    }
}

/******************************************************
 processSelectionButtonMask:
        process button mask in the case there is a
        selection active
 ******************************************************/

void MixerView::processSelectionButtonMask(unsigned int mask) {

	// B Modifier

    if (mask & EPBM_B) {

    } else {

        // A modifier

        if (mask & EPBM_A) {

        } else {

            // R Modifier

            if (mask & EPBM_R) {
                if (mask&EPBM_START) {
				    onStop() ;
                }
            } else {

                // No modifier
                if (mask & EPBM_START) {
                    onStart();
                }
            }
        }
    }
}

void MixerView::DrawView() {

    Clear();

    GUITextProperties props;
    GUIPoint pos=GetTitlePosition() ;
	GUIPoint anchor=GetAnchor() ;
	char hex[3] ;

// Draw title

	SetColor(CD_NORMAL) ;

    Player *player = Player::GetInstance();

    std::ostringstream os;

    os << ((player->GetSequencerMode() == SM_SONG) ? "Song" : "Live");

    std::string buffer(os.str());

    if (!drawTopBar(TAB_MIX, ""))
        DrawString(pos._x, pos._y, buffer.c_str(), props);
    else {   // trk2als: con figuras, la mixer es otra: tiras de volumen
        mixerRow_ = 1;
        drawStrips();
        drawHelpBar(fxRow_ <= ROW_FX2 ? "A:abrir el efecto;B+SEL:apagar / prender;B+A:borrarlo;SEL+L:deshacer;SEL+R:rehacer;^v:FX, envíos, volumen;<>:elegir pista;START:play / stop"
                    : fxRow_ == ROW_VOL ? "<>:elegir pista;^:sus envíos y efectos;A+^v:volumen;A+<>:volumen, fino;B+A:volumen a tope;B+SEL:mute;B+START:solo;B:quitar mutes y solos;R:ver el master;master:su fader es el volumen del proyecto;L:quitarlo;START:play / stop;SEL+^:a la Session"
                               : "<>:elegir pista;^v:FX, envíos, volumen;A+^v:cuánto manda;A+<>:de 1 en 1;B+A:no manda nada;SEL+clic de palanca:mapear el envío;clic con la palanca empujada:fijar;master, ECO:A+<> cada cuánto;master, ECO:A+^v cuánto regresa;master, REV:A+^v tamaño;master, REV:A+<> brillo;START:play / stop;SEL+^:a la Session");
        if (mapState_) {   // trk2als: mapear el envío
            std::string name, line;
            stickMapLine(name, line);
            SampleInstrument *si = stickTarget();
            std::string warn = (si && mapState_ == 2) ? InstrumentView::StickAlready(si, mapAxis_, fxRow_ == ROW_ECO ? SIP_P_SEND0 : SIP_P_SEND1) : "";
            InstrumentView::DrawStickDialog(*this, mapState_, mapAxis_, name.c_str(), line.c_str(), warn.c_str());
        }
        return;
    }

    // Draw mixer grid with row labels
    pos = anchor;
    short dx = 3;
    Mixer *mixer = Mixer::GetInstance();
    Player *playerInst = Player::GetInstance();
    GUITextProperties rowLabelProps;

    // Row 0: Track number / Solo / Mute
    if (mixerRow_ == 0) {
        rowLabelProps.invert_ = true;
        SetColor(CD_HILITE2);
    } else {
        rowLabelProps.invert_ = false;
        SetColor(CD_NORMAL);
    }
    DrawString(pos._x - 3, pos._y, " ", rowLabelProps);

    for (int i = 0; i < 8; i++) {
        props.invert_ = (i == viewData_->mixerCol_ && mixerRow_ == 0);
        SetColor((i == viewData_->mixerCol_ && mixerRow_ == 0) ? CD_HILITE2
                                                               : CD_COL_TITLE);

        if (playerInst->IsChannelMuted(i)) {
            DrawString(pos._x, pos._y, "M ", props);
        } else {
            int bus = mixer->GetBus(i);
            hex2char(bus, hex);
            DrawString(pos._x, pos._y, hex, props);
        }
        pos._x += dx;
    }

    // Row 1: volumes
    pos = anchor;
    pos._y += 1;
    if (mixerRow_ == 1) {
        rowLabelProps.invert_ = true;
        SetColor(CD_HILITE2);
    } else {
        rowLabelProps.invert_ = false;
        SetColor(CD_NORMAL);
    }
    DrawString(pos._x - 5, pos._y, "VOL", rowLabelProps);

    pos._x = anchor._x;
    for (int i = 0; i < 8; i++) {
        props.invert_ = (i == viewData_->mixerCol_ && mixerRow_ == 1);
        SetColor((i == viewData_->mixerCol_ && mixerRow_ == 1) ? CD_HILITE2
                                                               : CD_NORMAL);

        int vol = mixer->GetChannelVolume(i);
        hex2char(vol, hex);
        DrawString(pos._x, pos._y, hex, props);
        pos._x += dx;
    }

    // Row 2: HPF mode
    pos = anchor;
    pos._y += 3;
    if (mixerRow_ == 2) {
        rowLabelProps.invert_ = true;
        SetColor(CD_HILITE2);
    } else {
        rowLabelProps.invert_ = false;
        SetColor(CD_NORMAL);
    }
    DrawString(pos._x - 5, pos._y, "HPF", rowLabelProps);

    pos._x = anchor._x;
    for (int i = 0; i < 8; i++) {
        props.invert_ = (i == viewData_->mixerCol_ && mixerRow_ == 2);
        SetColor((i == viewData_->mixerCol_ && mixerRow_ == 2) ? CD_HILITE2 : CD_NORMAL);

        int hpf = mixer->GetChannelHPF(i);
        char code[4];
        if (hpf == 0) {
            code[0] = '-';
            code[1] = '-';
            code[2] = ' ';
            code[3] = '\0';
        } else if (hpf == 1) {
            code[0] = '2'; code[1] = '0'; code[2] = ' '; code[3] = '\0';
        } else {
            code[0] = '9'; code[1] = '0'; code[2] = ' '; code[3] = '\0';
        }
        DrawString(pos._x, pos._y, code, props);
        pos._x += dx;
    }

    // Row 3: LPF frequency
    pos = anchor;
    pos._y += 4;
    if (mixerRow_ == 3) {
        rowLabelProps.invert_ = true;
        SetColor(CD_HILITE2);
    } else {
        rowLabelProps.invert_ = false;
        SetColor(CD_NORMAL);
    }
    DrawString(pos._x - 5, pos._y, "LPF", rowLabelProps);

    pos._x = anchor._x;
    for (int i = 0; i < 8; i++) {
        props.invert_ = (i == viewData_->mixerCol_ && mixerRow_ == 3);
        SetColor((i == viewData_->mixerCol_ && mixerRow_ == 3) ? CD_HILITE2 : CD_NORMAL);

        unsigned short lpf = mixer->GetChannelLPF(i);
        char lpfCode[5];
        if (lpf == 0) {
            lpfCode[0] = '-'; lpfCode[1] = '-'; lpfCode[2] = ' '; lpfCode[3] = '\0';
        } else if (lpf < 100) {
            lpfCode[0] = '0' + (lpf / 10);
            lpfCode[1] = '0' + (lpf % 10);
            lpfCode[2] = ' '; lpfCode[3] = '\0';
        } else if (lpf < 1000) {
            lpfCode[0] = '0' + (lpf / 100);
            lpfCode[1] = 'h';
            lpfCode[2] = ' '; lpfCode[3] = '\0';
        } else if (lpf < 10000) {
            lpfCode[0] = '0' + (lpf / 1000);
            lpfCode[1] = 'k';
            lpfCode[2] = ' '; lpfCode[3] = '\0';
        } else {
            lpfCode[0] = '0' + (lpf / 10000);
            lpfCode[1] = '0' + (lpf % 10000) / 1000;
            lpfCode[2] = 'k';
            lpfCode[3] = ' '; lpfCode[4] = '\0';
        }
        DrawString(pos._x, pos._y, lpfCode, props);
        pos._x += dx;
    }

    drawMap() ;
	drawNotes() ;
    EnableNotification();

    if (player->IsRunning()) {
        OnPlayerUpdate(PET_UPDATE);
    }

    // Draw VU bars at the end so they appear on top of everything
    // They will always show the empty dashes and smoothly decay when paused
    DrawVuBars();
    drawHelpBar("A+flechas:ajustar;SEL+<>:pantalla");
};

void MixerView::OnPlayerUpdate(PlayerEventType, unsigned int tick) {

    Player *player = Player::GetInstance();
    if (SupportsShapes() && !View::miniLayout_) return;   // trk2als: con figuras, solo las tiras

    // Draw clipping indicator & CPU usage

    GUIPoint anchor = GetAnchor();
    GUIPoint pos=anchor ;

    GUITextProperties props;
    SetColor(CD_NORMAL) ;

    if (View::miniLayout_) {
      pos._y=0 ;
      pos._x=25 ;
    } else {
      pos=anchor ;
      pos._x+=25 ;
    }

    if (player->Clipped()) {
        DrawString(pos._x, pos._y, "clip", props);
    } else {
        DrawString(pos._x, pos._y, "----", props);
    }
    char strbuffer[24];
    pos._y += 1;
    loadText(strbuffer);   // trk2als: carga en la Mac y estimado en la consola
    DrawString(pos._x, pos._y, strbuffer, props);

    System *sys = System::GetInstance();
    int batt=sys->GetBatteryLevel() ;
    if (batt>=0) {
		if (batt<90) {
			SetColor(CD_HILITE2) ;
			invertBatt_=!invertBatt_ ;
		} else {
			invertBatt_=false ;
		} ;
		props.invert_=invertBatt_ ;

	    pos._y+=1 ;
        sprintf(strbuffer, "%3.3d", batt);
        DrawString(pos._x,pos._y,strbuffer,props) ;
    }
    SetColor(CD_NORMAL);
    props.invert_=false ;
    int time=int(player->GetPlayTime()) ;
    int mi=time/60 ;
    int se=time-mi*60 ;
    sprintf(strbuffer, "%2.2d:%2.2d", mi, se);
    pos._y += 1;
    DrawString(pos._x,pos._y,strbuffer,props) ;

    drawNotes() ;
};

/******************************************************
 DrawVuBars:
        Draw VU meters below the mixer controls
        Called from both AnimationUpdate and DrawView to ensure
        bars are always visible and never flicker
 ******************************************************/

void MixerView::DrawVuBars() {
    Player *player = Player::GetInstance();

    GUIPoint vuPos = GetAnchor();
    vuPos._y += 16; // Position below the row labels (bus, vol, hpf, lpf)

    GUITextProperties vuProps;
    vuProps.invert_ = true;

    short dx = 3;             // 3 chars per channel (L and R + 1 space)
    short masterSpacing = 1;  // Extra spacing before Master column (matches grid)

    // Read peak levels for all 9 channels
    float peakLevelsL[9];
    float peakLevelsR[9];

    if (!player->IsRunning()) {
        for (int i = 0; i < 9; i++) {
            peakLevelsL[i] = peakLevelsR[i] = 0.0f;
        }
    } else {
        MixerService *ms = MixerService::GetInstance();
        
        // Channels 0-7: Read pre-volume peaks
        for (int i = 0; i < 8; i++) {
            MixBus *bus = ms->GetMixBus(i);
            if (bus) {
                uint32_t level = bus->GetPreMasterVolumePeakLevel();
                peakLevelsL[i] = (float)((level >> 16) & 0xFFFF) / 32767.0f;
                peakLevelsR[i] = (float)(level & 0xFFFF) / 32767.0f;
            } else {
                peakLevelsL[i] = peakLevelsR[i] = 0.0f;
            }
        }
        
        // Channel 8 (Master): Read post-volume peaks
        uint32_t masterLevel = ms->GetMasterPeakLevel();
        peakLevelsL[8] = (float)((masterLevel >> 16) & 0xFFFF) / 32767.0f;
        peakLevelsR[8] = (float)(masterLevel & 0xFFFF) / 32767.0f;
    }

    // Update bar heights with slew rate decay for all 9 channels using utility
    int displayHeightsL[9];
    int displayHeightsR[9];
    UpdateVuBarHeights(vuBarHeightsL_, displayHeightsL, peakLevelsL, 9);
    UpdateVuBarHeights(vuBarHeightsR_, displayHeightsR, peakLevelsR, 9);

    // Draw vertical VU bars for all 9 channels (L and R for each)
    for (int row = 0; row < VU_METER_HEIGHT; row++) {
        SetColor(GetVuBarColor(row));

        // Draw channels 0-7
        for (int i = 0; i < 8; i++) {
            GUIPoint pos = vuPos;
            pos._x += i * dx;
            pos._y -= row;

            // Left channel
            DrawVuBarRow(this, pos, row, displayHeightsL[i], vuProps, GetVuBarColor(row));

            // Right channel at x+1
            pos._x += 1;
            DrawVuBarRow(this, pos, row, displayHeightsR[i], vuProps,
                         GetVuBarColor(row));
        }

        // Draw Master channel with spacing
        GUIPoint masterPos = vuPos;
        masterPos._x += 8 * dx + masterSpacing;
        masterPos._y -= row;

        // Master left channel
        DrawVuBarRow(this, masterPos, row, displayHeightsL[8], vuProps, GetVuBarColor(row));

        // Master right channel at x+1
        masterPos._x += 1;
        DrawVuBarRow(this, masterPos, row, displayHeightsR[8], vuProps, GetVuBarColor(row));
    }

    SetColor(CD_NORMAL);
}

void MixerView::AnimationUpdate() {
    if (View::physMask_ & EPBM_A) moveTick();   // trk2als: lo que se mueve con A: grabar / capturar
    if (mapState_) {   // trk2als: mapeando: la palanca que se mueva
        int best = InstrumentView::StickPickAxis();
        if (best >= 0 && (best != mapAxis_ || mapState_ != 2)) { mapAxis_ = best; mapState_ = 2; isDirty_ = true; ClearShapes(); DrawView(); }
        return;
    }
    if (SupportsShapes() && !View::miniLayout_) {
        // los medidores: ~12 veces por segundo y solo si alguno cambió a la
        // vista (repintar toda la pantalla a cada paso ahogaba al audio)
        if (HasModal()) return;
        unsigned long now = System::GetInstance()->GetClock();
        if (now - lastVu_ < 80) return;
        lastVu_ = now;
        updateVu();
        bool changed = false;
        for (int i = 0; i < 9; i++) {
            int l = int(vuL_[i] * 10 + 0.5f), r = int(vuR_[i] * 10 + 0.5f);   // 10 escalones, como en la Session
            if (l != vuShown_[i * 2] || r != vuShown_[i * 2 + 1]) changed = true;
        }
        {   // la carga: se revisa una vez por segundo
            static int tick = 0;
            if (++tick >= 12) {
                tick = 0;
                char lt[24];
                loadText(lt);
                if (atoi(lt + 2) != loadShown) changed = true;
            }
        }
        if (changed) { ClearShapes(); DrawView(); }   // (sin vaciar, las figuras se iban encimando sin fin)
        return;
    }
    DrawVuBars();
}

// trk2als: de 0..1 (pico) a la altura de la barra: en dB, 48 dB de recorrido
static float vuFrac(float p) {
    if (p <= 0.004f) return 0;
    float f = (20.0f * log10f(p) + 48.0f) / 48.0f;
    return f < 0 ? 0 : (f > 1 ? 1 : f);
}

void MixerView::updateVu() {
    Player *player = Player::GetInstance();
    // los picos (antes del volumen de la pista; el master, ya con todo)
    float pl[9], pr[9];
    for (int i = 0; i < 9; i++) pl[i] = pr[i] = 0;
    if (player->IsRunning()) {
        MixerService *ms = MixerService::GetInstance();
        for (int i = 0; i < 8; i++) {
            MixBus *bus = ms->GetMixBus(i);
            if (!bus) continue;
            uint32_t level = bus->GetPreMasterVolumePeakLevel();
            pl[i] = (float)((level >> 16) & 0xFFFF) / 32767.0f;
            pr[i] = (float)(level & 0xFFFF) / 32767.0f;
        }
        uint32_t ml = ms->GetMasterPeakLevel();
        pl[8] = (float)((ml >> 16) & 0xFFFF) / 32767.0f;
        pr[8] = (float)(ml & 0xFFFF) / 32767.0f;
    }
    for (int i = 0; i < 9; i++) {   // suben de golpe, bajan suave
        float l = vuFrac(pl[i]), r = vuFrac(pr[i]);
        vuL_[i] = (l > vuL_[i]) ? l : vuL_[i] * 0.85f + l * 0.15f;
        vuR_[i] = (r > vuR_[i]) ? r : vuR_[i] * 0.85f + r * 0.15f;
    }
}

void MixerView::drawStrips() {
    GUIColor bg = ColorOf(CD_BACKGROUND), fg = ColorOf(CD_NORMAL);
    GUIColor panel = Mix(bg, fg, 9), slot = Mix(bg, fg, 16), dim = Mix(bg, fg, 50);
    Player *player = Player::GetInstance();
    Mixer *mixer = Mixer::GetInstance();
    Project *project = viewData_->project_;
    for (int i = 0; i < 9; i++) { vuShown_[i * 2] = int(vuL_[i] * 10 + 0.5f); vuShown_[i * 2 + 1] = int(vuR_[i] * 10 + 0.5f); }
    // trk2als: arriba cuatro renglones iguales (FX 1, FX 2, ECO, REV) y abajo los faders
    const int RY = 44, RH = 54, RS = 58;   // (renglón r: RY + r * RS)
    const int PY = RY + 4 * RS, PH = 474 - PY, TOP = PY + 36, HT = PH - 70;
    // las mismas columnas que la Session (su columna de escenas queda libre)
    const int GAP = 4, X0 = 6 + 60 + GAP + 2;
    int trackCount = project->TrackCount();
    const int NCOL = trackCount > Project::MaxTracks() ? trackCount : Project::MaxTracks();
    const int COLW = (640 - 6 - X0 + GAP) / NCOL;
    const int w = COLW - GAP;
    // el master: en la última columna si está libre; si no, encima de ella con R (L lo quita)
    bool lastFree = !project->TrackExists(NCOL - 1);
    bool master = lastFree || masterOn_;
    for (int i = 0; i < NCOL && i < 8; i++) {
        if (master && i == NCOL - 1) break;
        int x = X0 + i * COLW;
        bool exists = project->TrackExists(i);
        bool muted = player->IsChannelMuted(i);
        GUIColor tc = TrackColor(i);
        FillRect(x, PY, w, PH, exists ? panel : Mix(bg, fg, 4), 8);
        if (i == viewData_->mixerCol_ && fxRow_ == ROW_VOL && !surfCursorHidden_) FrameRect(x - 3, PY - 3, w + 6, PH + 6, fg, 10, 3);
        // sus dos efectos, como los lugares de Live: cuadrito amarillo = prendido
        for (int s = 0; s < 2; s++) {
            int cy = RY + s * RS;
            drawFxSlot(x, cy, w, RH, exists ? i : -1, s, exists ? panel : Mix(bg, fg, 4));
            if (i == viewData_->mixerCol_ && fxRow_ == s && !surfCursorHidden_) FrameRect(x - 3, cy - 3, w + 6, RH + 6, fg, 8, 3);
        }
        // sus envíos: cuánto manda al ECO y a la REVERB
        for (int r = 0; r < 2; r++) {
            int cy = RY + (2 + r) * RS;
            FillRect(x, cy, w, RH, exists ? panel : Mix(bg, fg, 4), 6);
            if (exists) {
                int v = mixer->GetSend(r == 0 ? Mixer::SEND_ECO : Mixer::SEND_REV, i);
                // trk2als: con una curva sonando: el valor que va y su puntito
                int av = 0;
                bool autoOn = InsertFx::GetSendAuto(i, r, av);
                if (!autoOn && !Player::GetInstance()->IsRunning()) autoOn = laneValue(i, r ? (unsigned int)SIP_P_SEND1 : (unsigned int)SIP_P_SEND0, av);   // (detenido: la curva del clip)
                if (autoOn) { v = av; FillRect(x + w - 14, cy + 6, 8, 8, ColorOf(CD_HILITE1), 4); }
                char t[8];
                if (v > 0) snprintf(t, sizeof(t), "%d", v); else strcpy(t, "--");
                DrawText(x + (w - 16 * int(strlen(t))) / 2, cy + 12, t, v > 0 ? fg : Mix(bg, fg, 18), 1);
                FillRect(x + 10, cy + 40, w - 20, 6, slot, 3);
                if (v > 0) FillRect(x + 10, cy + 40, 6 + (w - 26) * v / 100, 6, tc, 3);
            }
            if (i == viewData_->mixerCol_ && fxRow_ == ROW_ECO + r && !surfCursorHidden_) FrameRect(x - 3, cy - 3, w + 6, RH + 6, fg, 8, 3);
        }
        // el nombre: tres letras, en el color de la pista
        char nm[4] = "---";
        if (exists) {
            const char *tn = project->GetTrackName(i);
            int n = 0;
            for (const char *q = tn; q && *q && n < 3; q++)
                if (*q != ' ' && (unsigned char)*q < 0x80) nm[n++] = toupper((unsigned char)*q);
            nm[n] = 0;
            // sin nombre propio ("MIDI 3", "AUDIO 5"): la letra y su número
            if (tn && (!strncmp(tn, "MIDI ", 5) || !strncmp(tn, "AUDIO ", 6))) {
                snprintf(nm, sizeof(nm), "%c%d", tn[0], (i + 1) % 10);
                n = int(strlen(nm));
            }
            FillRect(x + 4, PY + 6, w - 8, 24, tc, 5);
            DrawText(x + (w - 16 * n) / 2 + 1, PY + 10, nm, bg, 1);
        } else DrawText(x + (w - 48) / 2, PY + 10, nm, Mix(bg, fg, 18), 1);
        // el volumen (en dB: 48 dB de recorrido) y, al lado, el medidor
        int vol = mixer->GetChannelVolume(i);
        {   // trk2als: con una curva sonando: el volumen que va, y su puntito
            int av;
            bool on = exists && InsertFx::GetSendAuto(i, 2, av);
            if (exists && !on && !Player::GetInstance()->IsRunning()) on = laneValue(i, (unsigned int)SIP_P_VOL, av);
            if (on) { vol = av; FillRect(x + w - 14, PY + 36, 8, 8, ColorOf(CD_HILITE1), 4); }
        }
        float db = (vol > 0) ? 20.0f * log10f(vol / 255.0f) : -99.0f;
        float fr = (db + 48.0f) / 48.0f;
        if (fr < 0) fr = 0;
        // trk2als: como en Live: un solo medidor estéreo y, pegado a su
        // izquierda, el triángulo del volumen (todo en uno)
        // (más bajito que antes: el triángulo arriba no choca con el nombre)
        const int MT = TOP + 12, MH = HT - 14;
        int mx = x + (w - 23) / 2 + 7;
        drawMeter(mx, MT, MH, exists ? vuShown_[i * 2] : 0, exists ? vuShown_[i * 2 + 1] : 0, slot);
        if (!exists) continue;
        {   // el triángulo, chato (14 de ancho, 11 de alto)
            int vy = MT + MH - int(MH * fr);
            GUIColor tri = muted ? Mix(bg, fg, 35) : fg;
            for (int k = 0; k < 14; k++) { int hh = 5 - 5 * k / 14 ; FillRect(mx - 18 + k, vy - hh, 1, 2 * hh + 1, tri); }
        }
        if (muted || soloChannel_ == i) {
            // los mismos colores que la M y la S de la Session
            bool solo = (soloChannel_ == i);
            FillRect(x + 6, TOP + HT + 4, w - 12, 22, solo ? ColorOf(CD_HILITE2) : ColorOf(CD_MUTE), 4);
            DrawText(x + (w - 16) / 2 + 1, TOP + HT + 7, solo ? "S" : "M", bg, 1);
        } else {
            char t[8];
            if (vol <= 0) strcpy(t, "off");
            else snprintf(t, sizeof(t), "%+d", int(db < 0 ? db - 0.5f : db + 0.5f));
            DrawText(x + (w - 16 * int(strlen(t))) / 2 + 1, TOP + HT + 7, t, fg, 1);
        }
    }
    // trk2als: el cuadro de 4 pistas del Mikro (el mismo que en la Session)
    for (int si = 0; si < Surfaces::Count(); si++) {
        ControlSurface *surf = Surfaces::Get(si);
        if (!surf || !surf->Connected()) continue;
        int c0 = surf->MixBox();
        if (c0 < 0) continue;
        int last = NCOL - (master ? 1 : 0);   // (sin la columna del master)
        int cw = c0 + 4 <= last ? 4 : last - c0;
        if (cw > 0) FrameRect(X0 + c0 * COLW - 6, PY - 6, cw * COLW - GAP + 12, PH + 12, GUIColor(0xF0, 0x7A, 0x1E), 6, 3);
    }
    {   // la carga del audio (lo que era "rg"), donde la pone la Session
        char lt[24], ld[8];
        loadText(lt);
        int load = atoi(lt + 2);
        loadShown = load;
        if (load >= 100) snprintf(ld, sizeof(ld), "MAX"); else snprintf(ld, sizeof(ld), "%d%%", load);
        bool clip = player->Clipped();
        const char *txt = clip ? "CLP" : ld;
        FillRect(6, 442, 60, 32, panel, 3);
        DrawText(6 + (60 - 16 * int(strlen(txt))) / 2, 442 + 8, txt,
                 (clip || load >= 80) ? ColorOf(CD_MUTE) : dim, 1);
    }
    // las filas, con su nombre (donde la Session pone las escenas)
    {
        static const char *rn[4] = {"FX1", "FX2", "ECO", "REV"};
        for (int r = 0; r < 4; r++) {
            FillRect(6, RY + r * RS, 60, RH, panel, 5);
            DrawText(12, RY + r * RS + 19, rn[r], fxRow_ == r ? fg : dim, 1);
        }
    }
    if (master) {   // el master: sus dos efectos, el ECO y la REV, y abajo sus dos medidores
        int x = X0 + (NCOL - 1) * COLW;
        for (int s = 0; s < 2; s++) {
            int cy = RY + s * RS;
            drawFxSlot(x, cy, w, RH, InsertFx::MASTER, s, Mix(bg, fg, 14));
            if (viewData_->mixerCol_ == NCOL - 1 && fxRow_ == s) FrameRect(x - 3, cy - 3, w + 6, RH + 6, fg, 8, 3);
        }
        for (int r = 0; r < 2; r++) {
            int cy = RY + (2 + r) * RS;
            FillRect(x, cy, w, RH, Mix(bg, fg, 14), 6);
            char t[12];
            int bar;
            if (r == 0) {
                snprintf(t, sizeof(t), "%s", SendBus::EcoName(mixer->GetFx(Mixer::FX_ECO_TIME)));
                bar = mixer->GetFx(Mixer::FX_ECO_BACK);   // cuánto regresa
            } else {
                float secs = 0.5f * powf(20.0f, mixer->GetFx(Mixer::FX_REV_SIZE) / 100.0f);   // lo que dura
                if (secs < 9.95f) snprintf(t, sizeof(t), "%.1fs", secs); else snprintf(t, sizeof(t), "%ds", int(secs + 0.5f));
                bar = mixer->GetFx(Mixer::FX_REV_TONE);   // el brillo
            }
            DrawText(x + (w - 16 * int(strlen(t))) / 2, cy + 12, t, fg, 1);
            FillRect(x + 10, cy + 40, w - 20, 6, Mix(bg, fg, 24), 3);
            if (bar > 0) FillRect(x + 10, cy + 40, 6 + (w - 26) * bar / 100, 6, fg, 3);
            if (viewData_->mixerCol_ == NCOL - 1 && fxRow_ == ROW_ECO + r) FrameRect(x - 3, cy - 3, w + 6, RH + 6, fg, 8, 3);
        }
        FillRect(x, PY, w, PH, panel, 8);
        if (!lastFree) FrameRect(x, PY, w, PH, dim, 8, 2);   // encima de una pista: se nota que es otra cosa
        DrawText(x + (w - 48) / 2, PY + 10, "MAS", dim, 1);
        // trk2als: su fader, como el de las pistas: el triángulo pegado al
        // medidor y abajo los dB (el volumen del proyecto)
        const int MT = TOP + 12, MH = HT - 14;
        int mx = x + (w - 23) / 2 + 7;
        drawMeter(mx, MT, MH, vuShown_[16], vuShown_[17], slot, player->Clipped());
        int mvol = project->GetMasterVolume();
        float mdb = 80.0f * log10f((mvol > 0 ? mvol : 1) / 100.0f);
        float mfr = (mdb + 48.0f) / 48.0f;
        if (mfr < 0) mfr = 0;
        {
            int vy = MT + MH - int(MH * mfr);
            for (int k = 0; k < 14; k++) { int hh = 5 - 5 * k / 14 ; FillRect(mx - 18 + k, vy - hh, 1, 2 * hh + 1, fg); }
        }
        {
            char t[8];
            snprintf(t, sizeof(t), "%+d", int(mdb < 0 ? mdb - 0.5f : mdb + 0.5f));
            DrawText(x + (w - 16 * int(strlen(t))) / 2 + 1, TOP + HT + 7, t, fg, 1);
        }
        if (viewData_->mixerCol_ == NCOL - 1 && fxRow_ == ROW_VOL && !surfCursorHidden_) FrameRect(x - 3, PY - 3, w + 6, PH + 6, fg, 10, 3);
    }
}

// trk2als: el instrumento de la pista donde estás (si es de los que tienen palancas)
SampleInstrument *MixerView::stickTarget() {
    int col = viewData_->mixerCol_;
    Project *p = viewData_->project_;
    if (!p || col < 0 || col >= SONG_CHANNEL_COUNT || !p->TrackExists(col)) return 0;
    int owner = p->GetTrackInstrument(col);
    if (owner < 0) return 0;
    I_Instrument *in = p->GetInstrumentBank()->GetInstrument(owner);
    return (in && in->GetType() == IT_SAMPLE) ? (SampleInstrument *)in : 0;
}

// el clic de una palanca parado en ECO o REV de una pista: a qué palanca va
void MixerView::StickClick(int p) {
    (void)p;
    if (mapState_ || !sendRow()) return;
    if (masterShown() && viewData_->mixerCol_ >= stripCols() - 1) return;   // (el master no tiene instrumento)
    if (!stickTarget()) { View::SetNotification("esa pista no tiene instrumento"); return; }
    mapAxis_ = -1;
    mapState_ = 1;
    chanchoStickPaused = true;
    isDirty_ = true;
    ClearShapes();
    DrawView();
}

void MixerView::stickMapLine(std::string &name, std::string &line) {
    name = fxRow_ == ROW_ECO ? "ENVIO 1" : "ENVIO 2";   // (por su lugar, no por el efecto: algún día pueden ser otros)
    line = name;
    SampleInstrument *si = stickTarget();
    if (!si || mapState_ != 2) return;
    FourCC id = fxRow_ == ROW_ECO ? SIP_P_SEND0 : SIP_P_SEND1;
    const SampleInstrument::StickMap *mp;
    int n = si->StickMaps(mp);
    std::string have;
    int cnt = 0;
    for (int i = 0; i < n; i++)
        if (mp[i].axis == mapAxis_ && mp[i].id != id) { if (cnt++) have += " "; have += InstrumentView::StickNameOf(si, mp[i].id); }
    if (!have.empty()) line = have + " + " + name;
}

/************************************************************
 trk2als: los efectos de cada pista en la mixer (como los lugares de Live)
 ************************************************************/

static const char *fxShort(int t) {   // los nombres caben en la cajita
    static const char *n[InsertFx::TYPES] = {"", "FILT", "EQ", "SAT", "DUCK", "CRSH", "CHOR"};
    return (t > 0 && t < InsertFx::TYPES) ? n[t] : "";
}

void MixerView::drawFxSlot(int x, int y, int w, int h, int chain, int slot, GUIColor bgc) {
    GUIColor bg = ColorOf(CD_BACKGROUND), fg = ColorOf(CD_NORMAL);
    FillRect(x, y, w, h, bgc, 6);
    if (chain < 0) return;
    Mixer *mx = Mixer::GetInstance();
    int t = mx->GetFxType(chain, slot);
    if (t <= 0) {
        const char *e = (w >= 88) ? "vacío" : "--";
        DrawText(x + (w - 16 * 5 * (w >= 88) - 32 * (w < 88)) / 2, y + (h - 16) / 2, e, Mix(bg, fg, 22), 1);
        return;
    }
    bool off = mx->GetFxOff(chain, slot);
    // el cuadrito: amarillo prendido, oscuro apagado
    FillRect(x + 6, y + 6, 12, 12, off ? Mix(bg, fg, 22) : GUIColor(0xFF, 0xCC, 0x00), 3);
    const char *nm = fxShort(t);
    int n = int(strlen(nm));
    bool sc = (t == InsertFx::DUCK && InsertFx::DuckSource());   // trk2als: el DUCK con sidechain: abajito, de quién
    DrawText(x + (w - 16 * n) / 2 + 1, y + (h - 16) / 2 + (sc ? -4 : 4), nm, off ? Mix(bg, fg, 40) : fg, 1);
    if (sc) {
        char b[16];
        snprintf(b, sizeof(b), "<%s", InsertFx::DuckPadLabel());
        int bn = int(strlen(b));
        DrawText(x + (w - 16 * bn) / 2 + 1, y + h - 20, b, off ? Mix(bg, fg, 40) : GUIColor(0xFF, 0xCC, 0x00), 1);
    }
}

// trk2als: el medidor estéreo, como en Live: dos barritas, verde y arriba amarillo
// (vu: 0..10, a escalones); rojo si el master se pasa
void MixerView::drawMeter(int x, int top, int ht, int vl, int vr, GUIColor slot, bool clip) {
    GUIColor green(46, 170, 80), yellow(232, 190, 40), red(230, 70, 60);
    int yel = top + ht - ht * 3 / 4;   // desde aquí, amarillo
    const int BW = 10;   // (más gorditas)
    for (int k = 0; k < 2; k++) {
        int bx = x + k * (BW + 3), v = k ? vr : vl;
        FillRect(bx, top, BW, ht, slot, 3);
        int vh = ht * v / 10;
        if (vh <= 2) continue;
        int y0 = top + ht - vh;
        if (clip) { FillRect(bx, y0, BW, vh, red, 3); continue; }
        FillRect(bx, y0 > yel ? y0 : yel, BW, top + ht - (y0 > yel ? y0 : yel), green, 3);
        if (y0 < yel) FillRect(bx, y0, BW, yel - y0, yellow, 3);
    }
}

int MixerView::fxCol() {
    int col = viewData_->mixerCol_;
    if (col == stripCols() - 1 && masterShown()) return InsertFx::MASTER;
    if (col < 0 || col > 7 || !viewData_->project_->TrackExists(col)) return -1;
    return col;
}

void MixerView::fxToggleOff() {
    int c = fxCol(), s = fxRow_;
    if (c < 0 || s < 0 || s > 1) return;
    Mixer *mx = Mixer::GetInstance();
    if (mx->GetFxType(c, s) <= 0) { View::SetNotification("aquí no hay efecto"); return; }
    MixSnap before;
    takeSnap(before);
    pushUndo(before);
    bool off = !mx->GetFxOff(c, s);
    mx->SetFxOff(c, s, off);
    View::SetNotification(off ? "FX apagado" : "FX prendido");
    isDirty_ = true;
}

// las curvas de ese lugar en los clips de la pista (se van con el efecto)
static void fxLaneClips(ViewData *vd, int c, int slot, std::vector<int> &out) {
    out.clear();
    if (c < 0 || c >= 8) return;
    Song *song = vd->song_;
    bool audio = vd->project_->IsAudioChannel(c);
    for (int row = 0; row < SONG_ROW_COUNT; row++) {
        int id = song->data_[c + SONG_CHANNEL_COUNT * row];
        if (id >= CLIP_COUNT) continue;
        if (audio) id += AUDIO_LANE_BASE;
        bool seen = false;
        for (size_t k = 0; k < out.size() && !seen; k++) seen = (out[k] == id);
        if (seen) continue;
        Clip &cl = song->LaneClip(id);
        for (size_t l = 0; l < cl.lanes.size(); l++) {
            int fs, fp;
            if (cl.lanes[l].pad < 0 && InsertFx::IsParamId(cl.lanes[l].target, fs, fp) && fs == slot) { out.push_back(id); break; }
        }
    }
}

void MixerView::fxDelete() {
    int c = fxCol(), s = fxRow_;
    if (c < 0 || s < 0 || s > 1) return;
    Mixer *mx = Mixer::GetInstance();
    if (mx->GetFxType(c, s) <= 0) { View::SetNotification("ya está vacío"); return; }
    MixSnap before;
    takeSnap(before);
    std::vector<int> ids;
    fxLaneClips(viewData_, c, s, ids);
    Song *song = viewData_->song_;
    for (size_t k = 0; k < ids.size(); k++) before.lanes.push_back(std::make_pair(ids[k], song->LaneClip(ids[k]).lanes));
    pushUndo(before);
    MixerService::GetInstance()->Lock();
    mx->SetFxType(c, s, InsertFx::NONE);
    mx->SetFxOff(c, s, false);
    for (size_t k = 0; k < ids.size(); k++) {
        std::vector<AutoLane> &ls = song->LaneClip(ids[k]).lanes;
        for (size_t l = 0; l < ls.size();) {
            int fs, fp;
            if (ls[l].pad < 0 && InsertFx::IsParamId(ls[l].target, fs, fp) && fs == s) ls.erase(ls.begin() + l);
            else l++;
        }
    }
    MixerService::GetInstance()->Unlock();
    View::SetNotification("FX borrado · SEL+L lo regresa");
    isDirty_ = true;
}

// A en FX 1 / FX 2: el instrumento de esa pista, directo en sus tarjetas de FX
void MixerView::fxOpen() {
    int c = fxCol(), s = fxRow_;
    if (c < 0 || s < 0 || s > 1) return;
    Project *pj = viewData_->project_;
    int track = c;
    if (c == InsertFx::MASTER) {   // el master no tiene instrumento: sus tarjetas se ven desde el de una pista
        track = -1;
        if (masterPrevCol_ >= 0 && pj->GetTrackInstrument(masterPrevCol_) >= 0) track = masterPrevCol_;
        for (int t = 0; t < 8 && track < 0; t++) if (pj->GetTrackInstrument(t) >= 0) track = t;
        if (track < 0) { View::SetNotification("hace falta una pista MIDI para abrir los FX del master"); return; }
    }
    int ii = pj->GetTrackInstrument(track);
    if (ii < 0 && pj->IsAudioChannel(c)) {   // pista de audio: el loop del cursor, o el primero que haya
        Song *song = viewData_->song_;
        int row = viewData_->songY_ + viewData_->songOffset_;
        int v = (row >= 0 && row < SONG_ROW_COUNT) ? song->data_[c + SONG_CHANNEL_COUNT * row] : 0xFF;
        for (int r = 0; r < SONG_ROW_COUNT && v == 0xFF; r++) v = song->data_[c + SONG_CHANNEL_COUNT * r];
        ii = (v == 0xFF) ? -1 : v;
    }
    if (ii < 0) { View::SetNotification("esta pista no tiene dónde abrir sus FX"); return; }
    viewData_->currentInstrument_ = ii;
    viewData_->instrumentFromSong_ = true;
    viewData_->songX_ = track;
    viewData_->fxChainOverride_ = (c == InsertFx::MASTER) ? InsertFx::MASTER : -1;
    viewData_->fxOpenSlot_ = s;
    viewData_->fxFromMixer_ = true;
    backToMaster_ = (c == InsertFx::MASTER);
    ViewType vt = VT_INSTRUMENT;
    ViewEvent ve(VET_SWITCH_VIEW, &vt);
    SetChanged();
    NotifyObservers(&ve);
}

bool MixerView::MixSnap::sameMix(const MixSnap &o) const {
    return !memcmp(type, o.type, sizeof(type)) && !memcmp(off, o.off, sizeof(off)) && !memcmp(par, o.par, sizeof(par)) &&
           !memcmp(send, o.send, sizeof(send)) && !memcmp(vol, o.vol, sizeof(vol));
}

void MixerView::takeSnap(MixSnap &s) {
    Mixer *mx = Mixer::GetInstance();
    for (int c = 0; c < 9; c++)
        for (int k = 0; k < 2; k++) {
            s.type[c][k] = (unsigned char)mx->GetFxType(c, k);
            s.off[c][k] = mx->GetFxOff(c, k) ? 1 : 0;
            for (int p = 0; p < 6; p++) s.par[c][k][p] = (short)mx->GetFxPar(c, k, p);
        }
    for (int i = 0; i < 8; i++) {
        s.send[0][i] = (unsigned char)mx->GetSend(Mixer::SEND_ECO, i);
        s.send[1][i] = (unsigned char)mx->GetSend(Mixer::SEND_REV, i);
        s.vol[i] = (unsigned char)mx->GetChannelVolume(i);
    }
    s.lanes.clear();
}

void MixerView::putSnap(const MixSnap &s) {
    Mixer *mx = Mixer::GetInstance();
    MixerService::GetInstance()->Lock();
    for (int c = 0; c < 9; c++)
        for (int k = 0; k < 2; k++) {
            if (mx->GetFxType(c, k) != s.type[c][k]) mx->SetFxType(c, k, s.type[c][k]);
            mx->SetFxOff(c, k, s.off[c][k] != 0);
            for (int p = 0; p < 6; p++) mx->SetFxPar(c, k, p, s.par[c][k][p]);
        }
    for (int i = 0; i < 8; i++) {
        mx->SetSend(Mixer::SEND_ECO, i, s.send[0][i]);
        mx->SetSend(Mixer::SEND_REV, i, s.send[1][i]);
        mx->SetChannelVolume(i, s.vol[i]);
    }
    for (size_t k = 0; k < s.lanes.size(); k++) viewData_->song_->LaneClip(s.lanes[k].first).lanes = s.lanes[k].second;
    MixerService::GetInstance()->Unlock();
}

void MixerView::pushUndo(const MixSnap &s) {
    undo_.push_back(s);
    viewData_->UndoDid(ViewData::U_MIX);   // trk2als: (el deshacer global)
    if (undo_.size() > 48) undo_.erase(undo_.begin());
    redo_.clear();
}

bool MixerView::Undo(bool redo) {
    std::vector<MixSnap> &from = redo ? redo_ : undo_;
    std::vector<MixSnap> &to = redo ? undo_ : redo_;
    if (from.empty()) { View::SetNotification(redo ? "nada que rehacer" : "nada que deshacer"); return true; }
    MixSnap s = from.back();
    from.pop_back();
    MixSnap now;
    takeSnap(now);
    for (size_t k = 0; k < s.lanes.size(); k++)   // (las mismas curvas, como están ahora)
        now.lanes.push_back(std::make_pair(s.lanes[k].first, viewData_->song_->LaneClip(s.lanes[k].first).lanes));
    putSnap(s);
    to.push_back(now);
    View::SetNotification(redo ? "rehecho" : "deshecho");
    isDirty_ = true;
    return true;
}

// trk2als: la curva del envío w (0 ECO, 1 REV) en el clip que suena en la
// pista col: se borra (Select + L la regresa). false si no había
bool MixerView::sendCurveDelete(int col, int w) {
    if (col < 0 || col > 7) return false;
    int id = curveLaneId(col);   // (sonando o detenido: el clip de la pista)
    if (id < 0) return false;
    Song *song = viewData_->song_;
    unsigned int target = w ? (unsigned int)SIP_P_SEND1 : (unsigned int)SIP_P_SEND0;
    std::vector<AutoLane> &ls = song->LaneClip(id).lanes;
    bool has = false;
    for (size_t l = 0; l < ls.size() && !has; l++) has = (ls[l].pad < 0 && ls[l].target == target);
    if (!has) return false;
    MixSnap before;
    takeSnap(before);
    before.lanes.push_back(std::make_pair(id, ls));
    aSnapOn_ = false;   // (este paso ya va solo)
    pushUndo(before);
    MixerService::GetInstance()->Lock();
    for (size_t l = 0; l < ls.size();) {
        if (ls[l].pad < 0 && ls[l].target == target) ls.erase(ls.begin() + l);
        else l++;
    }
    InsertFx::ClearSendAuto(col, w);
    Mixer::GetInstance()->SetSend(w ? Mixer::SEND_REV : Mixer::SEND_ECO, col, 0);   // (y el envío queda en nada)
    MixerService::GetInstance()->Unlock();
    View::SetNotification(w ? "curva de REV borrada" : "curva de ECO borrada");
    return true;
}

/************************************************************
 trk2als: grabar y capturar en la mixer (envíos y volumen), y abrir su curva
 ************************************************************/

unsigned int MixerView::rowParam() {
    if (fxRow_ == ROW_ECO) return (unsigned int)SIP_P_SEND0;
    if (fxRow_ == ROW_REV) return (unsigned int)SIP_P_SEND1;
    if (fxRow_ == ROW_VOL) return (unsigned int)SIP_P_VOL;
    return 0;
}

int MixerView::rowValue(int col) {
    Mixer *mx = Mixer::GetInstance();
    if (fxRow_ == ROW_ECO) return mx->GetSend(Mixer::SEND_ECO, col);
    if (fxRow_ == ROW_REV) return mx->GetSend(Mixer::SEND_REV, col);
    return mx->GetChannelVolume(col);
}

int MixerView::laneIdNow(int ch) {
    if (ch < 0 || ch >= SONG_CHANNEL_COUNT) return -1;
    unsigned char c = viewData_->currentPlayChain_[ch];
    if (c >= CLIP_COUNT) return -1;
    if (viewData_->project_->IsAudioChannel(ch)) {
        viewData_->project_->AudioLaneClip(c);
        return c + AUDIO_LANE_BASE;
    }
    if (viewData_->song_->clips_->Get(c).IsEmpty()) return -1;
    return c;
}

void MixerView::ToggleAutoRec() {
    Player *player = Player::GetInstance();
    if (player->AutoRecState() != 0) {
        if (touching_) moveEnd();
        player->SetAutoRec(false);
        View::SetNotification("automatización: grabación apagada");
        isDirty_ = true;
        return;
    }
    int ch = viewData_->mixerCol_;
    if (fxCol() < 0 || fxCol() >= 8) { View::SetNotification("ponte en una pista para grabar"); return; }
    int row = viewData_->songY_ + viewData_->songOffset_;
    if (laneIdNow(ch) < 0 && viewData_->song_->data_[ch + SONG_CHANNEL_COUNT * row] == 0xFF) {
        View::SetNotification("no hay clip en la pista para grabar");
        return;
    }
    viewData_->songX_ = ch;
    if (!player->IsRunning()) {
        player->RequestCountIn();
        player->LaunchClip(ch, row);
        View::SetNotification("precuenta: 4 tiempos y graba");
    } else {
        if (player->ClipTickPos(ch) < 0) player->LaunchClip(ch, row);
        player->ArmAutoRec();
        View::SetNotification("graba desde el siguiente compás");
    }
    isDirty_ = true;
}

// A sostenida en ECO, REV o el volumen de una pista: grabando, se escribe
// en la curva (como en el instrumento: lo de antes se sobrescribe y al soltar
// vuelve a lo que había); sin grabar, se anota para capturar con Select + ★
void MixerView::moveTick() {
    unsigned int id = rowParam();
    int col = fxCol();
    if (!id || col < 0 || col >= 8) return;
    Player *player = Player::GetInstance();
    int pos = player->ClipTickPos(col);
    int clip = laneIdNow(col);
    int value = rowValue(col);
    bool moved = aSnapOn_ && (touching_ || capping_ || value != (fxRow_ == ROW_ECO ? aSnap_.send[0][col] : fxRow_ == ROW_REV ? aSnap_.send[1][col] : aSnap_.vol[col]));
    if (!moved) return;
    lastMoveMs_ = System::GetInstance()->GetClock();
    if (pos < 0 || clip < 0) { if (touching_ || capping_) moveEnd(); return; }
    Song *song = viewData_->song_;
    if (player->IsAutoRec()) {
        if (capping_) moveEnd();
        if (!touching_) {
            touching_ = true;
            touchId_ = id; touchCh_ = col; touchClip_ = clip; touchLast_ = -1;
            Clip &c = song->LaneClip(clip);
            AutoLane *l = c.FindLane(id, -1);
            touchHadOld_ = (l != 0);
            if (l) touchOld_ = *l;
            MixSnap before;   // un toque grabado se deshace de una vez
            takeSnap(before);
            before.lanes.push_back(std::make_pair(clip, c.lanes));
            pushUndo(before);
        }
        if (clip != touchClip_ || id != touchId_) { moveEnd(); return; }
        MixerService::GetInstance()->Lock();   // el audio lee las lanes
        Clip &c = song->LaneClip(touchClip_);
        AutoLane &lane = c.GetLane(touchId_, -1);
        std::vector<AutoPoint> &p = lane.points;
        int from = touchLast_ < 0 ? pos : touchLast_ + 1;
        int loopFrom = (c.loopStart >= 0 ? c.loopStart : 0) * CLIP_STEPS_PER_PAGE * CLIP_TICKS;
        bool wrapped = (touchLast_ >= 0 && pos < touchLast_);
        for (size_t k = 0; k < p.size();) {
            bool gone = wrapped ? (p[k].pos >= from || (p[k].pos >= loopFrom && p[k].pos <= pos)) : (p[k].pos >= from && p[k].pos <= pos);
            if (gone) p.erase(p.begin() + k); else k++;
        }
        if (wrapped) p.push_back(AutoPoint(loopFrom, value, false));
        p.push_back(AutoPoint(pos, value, false));
        lane.Sort();
        MixerService::GetInstance()->Unlock();
        touchLast_ = pos;
        player->OverrideAutomation(col, id);   // (lo que suena es la mano)
        return;
    }
    // sin grabar: la mano manda sobre la curva, y se anota
    player->OverrideAutomation(col, id);
    if (capping_ && (cap_.clip != clip || cap_.id != id)) moveEnd();
    if (!capping_) {
        capping_ = true;
        cap_.ch = col; cap_.clip = clip; cap_.id = id;
        cap_.base = fxRow_ == ROW_ECO ? aSnap_.send[0][col] : fxRow_ == ROW_REV ? aSnap_.send[1][col] : aSnap_.vol[col];
        cap_.pts.clear();
        capLast_ = -1;
    }
    if (capLast_ >= 0 && pos < capLast_) {   // el clip dio la vuelta: lo que va de este tramo
        cap_.pts.clear();
        Clip &c = song->LaneClip(clip);
        capLast_ = (c.loopStart >= 0 ? c.loopStart : 0) * CLIP_STEPS_PER_PAGE * CLIP_TICKS;
    }
    std::vector<AutoPoint> &p = cap_.pts;
    if (!p.empty() && p.back().pos == pos) p.back().value = value;
    else if (p.empty() || p.back().value != value) p.push_back(AutoPoint(pos, value, false));
    capLast_ = pos;
}

void MixerView::moveEnd() {
    if (touching_) {
        touching_ = false;
        MixerService::GetInstance()->Lock();
        Clip &c = viewData_->song_->LaneClip(touchClip_);
        AutoLane *lane = c.FindLane(touchId_, -1);
        if (lane) {
            int v;
            if (touchHadOld_ && touchLast_ >= 0 && touchOld_.ValueAt(touchLast_ + 1, v) && touchLast_ + 1 < c.Steps() * CLIP_TICKS) {
                lane->points.push_back(AutoPoint(touchLast_ + 1, v, false));
                lane->Sort();
            }
            std::vector<AutoPoint> out;
            for (size_t k = 0; k < lane->points.size(); k++) {
                const AutoPoint &a = lane->points[k];
                if (!out.empty() && !out.back().ramp && !a.ramp && out.back().value == a.value) continue;
                out.push_back(a);
            }
            lane->points = out;
        }
        MixerService::GetInstance()->Unlock();
        Player::GetInstance()->ReleaseOverride(touchCh_, touchId_);
    }
    if (capping_) {
        capping_ = false;
        if (!cap_.pts.empty()) {
            if (capLast_ > cap_.pts.back().pos) cap_.pts.push_back(AutoPoint(capLast_, cap_.pts.back().value, false));
            lastCap_ = cap_;
            hasCap_ = true;
        }
    }
    isDirty_ = true;
}

// Select + ★: lo último que se movió queda en la curva de su clip, en su
// lugar; antes y después la curva sigue como estaba (o con el valor de antes)
const char *MixerView::Capture() {
    if (capping_) moveEnd();
    if (!hasCap_ || lastCap_.pts.empty()) return "nada que capturar: mueve un envío o un volumen";
    const CapSeg &s = lastCap_;
    Song *song = viewData_->song_;
    Clip &c = song->LaneClip(s.clip);
    if (c.IsEmpty()) return "el clip ya no está";
    int total = c.Steps() * CLIP_TICKS;
    int from = s.pts.front().pos, to = s.pts.back().pos;
    if (from >= total) return "nada que capturar";
    if (to >= total) to = total - 1;
    MixSnap before;
    takeSnap(before);
    before.lanes.push_back(std::make_pair(s.clip, c.lanes));
    pushUndo(before);
    MixerService::GetInstance()->Lock();
    AutoLane *ol = c.FindLane(s.id, -1);
    bool had = ol && !ol->points.empty();
    AutoLane old;
    if (had) old = *ol;
    AutoLane &lane = c.GetLane(s.id, -1);
    std::vector<AutoPoint> &p = lane.points;
    for (size_t k = 0; k < p.size();) {
        if (p[k].pos >= from && p[k].pos <= to) p.erase(p.begin() + k); else k++;
    }
    if (!had && from > 0) p.push_back(AutoPoint(0, s.base, false));
    for (size_t k = 0; k < s.pts.size(); k++) if (s.pts[k].pos <= to) p.push_back(s.pts[k]);
    int after;
    if (to + 1 < total) {
        if (had && old.ValueAt(to + 1, after)) p.push_back(AutoPoint(to + 1, after, false));
        else if (!had) p.push_back(AutoPoint(to + 1, s.base, false));
    }
    lane.Sort();
    MixerService::GetInstance()->Unlock();
    Player::GetInstance()->ReleaseOverride(s.ch, s.id);
    hasCap_ = false;
    isDirty_ = true;
    return s.id == (unsigned int)SIP_P_VOL ? "volumen capturado · SEL+L lo quita"
         : s.id == (unsigned int)SIP_P_SEND0 ? "ECO capturado · SEL+L lo quita" : "REV capturado · SEL+L lo quita";
}

// A + L o Select + A: la curva del renglón (o la primera perilla del efecto)
// en el clip que suena (si no suena, el de la celda del cursor). A + L regresa
bool MixerView::openCurve() {
    int col = fxCol();
    if (col < 0 || col >= 8) { View::SetNotification("el master no lleva curvas (como en Live)"); return false; }
    Project *pj = viewData_->project_;
    Mixer *mx = Mixer::GetInstance();
    unsigned int id = rowParam();
    int mn = 0, mxv = 100, st = 1, bg = 10;
    char name[24], fmt[24];
    snprintf(fmt, sizeof(fmt), "%%d");
    if (fxRow_ == ROW_FX1 || fxRow_ == ROW_FX2) {
        int t = mx->GetFxType(col, fxRow_);
        if (t <= 0) { View::SetNotification("aquí no hay efecto"); return false; }
        id = InsertFx::ParamId(fxRow_, 0);
        mn = InsertFx::ParamMin(t, 0); mxv = InsertFx::ParamMax(t, 0);
        st = InsertFx::ParamStep(t, 0); bg = InsertFx::ParamBigStep(t, 0);
        snprintf(name, sizeof(name), "%s", InsertFx::ParamName(t, 0));
    } else if (fxRow_ == ROW_VOL) {
        mxv = 255; st = 1; bg = 16;
        snprintf(name, sizeof(name), "volumen");
    } else snprintf(name, sizeof(name), "%s", fxRow_ == ROW_ECO ? "ECO" : "REV");
    int cell = curveCell(col);
    if (cell < 0) { View::SetNotification("sin clip en esta pista"); return false; }
    bool audio = pj->IsAudioChannel(col);
    int instr = audio ? cell : pj->GetTrackInstrument(col);
    if (instr < 0) { View::SetNotification("esta pista no lleva curvas"); return false; }
    ViewData *vd = viewData_;
    vd->curveInstr_ = instr;
    vd->curveMin_ = mn; vd->curveMax_ = mxv; vd->curveStep_ = st; vd->curveBig_ = bg; vd->curveDisp_ = 0;
    vd->curveLog_ = false; vd->curveTime_ = false;
    snprintf(vd->curveName_, sizeof(vd->curveName_), "%s", name);
    snprintf(vd->curveFmt_, sizeof(vd->curveFmt_), "%s", fmt);
    vd->curveList_ = 0; vd->curveListN_ = 0;
    vd->curveID_ = id;
    vd->curveLastID_ = id;
    vd->curveFromMixer_ = true;
    if (audio) { vd->currentInstrument_ = cell; vd->instrumentFromSong_ = true; }
    else vd->currentChain_ = cell;
    vd->songX_ = col;
    ViewType vt = VT_CLIP;
    ViewEvent ve(VET_SWITCH_VIEW, &vt);
    SetChanged();
    NotifyObservers(&ve);
    return true;
}

int MixerView::curveCell(int col) {
    if (col < 0 || col >= SONG_CHANNEL_COUNT) return -1;
    Song *song = viewData_->song_;
    int cell = viewData_->currentPlayChain_[col];
    if (cell >= CLIP_COUNT || !Player::GetInstance()->IsRunning()) {
        int row = viewData_->songY_ + viewData_->songOffset_;
        cell = (row >= 0 && row < SONG_ROW_COUNT) ? song->data_[col + SONG_CHANNEL_COUNT * row] : 0xFF;
        for (int r = 0; r < SONG_ROW_COUNT && cell == 0xFF; r++) cell = song->data_[col + SONG_CHANNEL_COUNT * r];
    }
    return (cell == 0xFF || cell >= CLIP_COUNT) ? -1 : cell;
}

int MixerView::curveLaneId(int col) {
    int cell = curveCell(col);
    if (cell < 0) return -1;
    return viewData_->project_->IsAudioChannel(col) ? cell + AUDIO_LANE_BASE : cell;
}

bool MixerView::laneValue(int col, unsigned int id, int &v) {
    int lid = curveLaneId(col);
    if (lid < 0) return false;
    AutoLane *l = viewData_->song_->LaneClip(lid).FindLane(id, -1);
    return l && !l->points.empty() && l->ValueAt(0, v);
}
