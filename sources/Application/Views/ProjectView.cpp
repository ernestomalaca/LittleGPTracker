#include "ProjectView.h"
#include "Application/Views/MidiCapture.h"
#include "Application/Player/MidiMap.h"
#include "Application/Player/MidiOut.h"
#include "Application/Player/MidiKeys.h"
#include "Application/Player/AudioIO.h"
#include "Application/Instruments/SamplePool.h"
#include "Application/Utils/ProjectName.h"
#include "Application/Utils/Latin1.h"
#include <strings.h>
#include <stdint.h>
#include "Application/Player/Player.h"
#include "Application/Instruments/Sticks.h"
#ifdef WEBSERVER
#include "Services/Web/WebServer.h"
#endif
#include "Application/Mixer/MixerService.h"
#include "Application/Model/ProjectDatas.h"
#include "Application/Model/Scale.h"
#include "Application/Persistency/PersistencyService.h"
#include "Application/Views/ModalDialogs/MessageBox.h"
#include "Application/Views/ModalDialogs/NewProjectDialog.h"
#include "Application/Views/ModalDialogs/SelectProjectDialog.h"
#include "BaseClasses/UIActionField.h"
#include "BaseClasses/UIField.h"
#include "BaseClasses/UIIntVarField.h"
#include "BaseClasses/UIStaticField.h"
#include "BaseClasses/UITempoField.h"
#include "Services/Midi/MidiService.h"
#include "System/System/System.h"
#include "Application/Model/Config.h"
#include <cstdlib>
#include <unistd.h>
#include "System/Console/Trace.h"
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include "Application/AppWindow.h"
#include "System/FileSystem/FileSystem.h"

#define ACTION_PURGE            MAKE_FOURCC('P','U','R','G')
#define ACTION_SAVE             MAKE_FOURCC('S','A','V','E')
#define ACTION_SAVE_AS          MAKE_FOURCC('S','V','A','S')
#define ACTION_LOAD             MAKE_FOURCC('L','O','A','D')
#define ACTION_QUIT             MAKE_FOURCC('Q','U','I','T')
#define ACTION_PURGE_INSTRUMENT MAKE_FOURCC('P','R','G','I')
#define ACTION_TEMPO_CHANGED    MAKE_FOURCC('T','E','M','P')
#define ACTION_EXPORT_LIVE      MAKE_FOURCC('A','L','S','X')
#define ACTION_WEB              MAKE_FOURCC('W','E','B','!')   // trk2als: chancho.local
#define ACTION_COLLECT          MAKE_FOURCC('R','C','P','L')   // trk2als: recopilar y guardar

static void SaveAsProjectCallback(View &v,ModalView &dialog) {

    FileSystemService FSS;
    NewProjectDialog &npd=(NewProjectDialog &)dialog;

    if (dialog.GetReturnCode()>0) {
		std::string str_dstprjdir;
		std::string str_dstsmpdir;

		Path root("root:");
		str_dstprjdir = root.GetName() + "/" + npd.GetName();
		str_dstsmpdir = str_dstprjdir + "/samples/";

		Path path_srcprjdir("project:");
		Path path_srcsmpdir("project:samples");
		Path path_dstprjdir = Path(str_dstprjdir);
		Path path_dstsmpdir = Path(str_dstsmpdir);

        Path path_srclgptdatsav = path_srcprjdir.GetPath() + "lgptsav_tmp.dat";
        Path path_dstlgptdatsav = path_dstprjdir.GetPath() + "/lgptsav.dat";

		if (path_dstprjdir.Exists()) {
			Trace::Log("ProjectView", "Dst Dir '%s' Exist == true",
			path_dstprjdir.GetPath().c_str());
		} else {
			if (FileSystem::GetInstance()->MakeDir(path_dstprjdir.GetPath().c_str()).Failed()) {
				Trace::Log("ProjectView", "Failed to create dir '%s'", path_dstprjdir.GetPath().c_str());
				return;
			};

		if (FileSystem::GetInstance()->MakeDir(path_dstsmpdir.GetPath().c_str()).Failed()) {
			Trace::Log("ProjectView", "Failed to create sample dir '%s'", path_dstprjdir.GetPath().c_str());
			return;
		};

        if (FSS.Copy(path_srclgptdatsav, path_dstlgptdatsav) > -1) {
            FSS.Delete(path_srclgptdatsav);
        }

        // trk2als: la lista de samples por referencia va con el proyecto
        Path refSrc(path_srcprjdir.GetPath() + "samples.ref");
        if (refSrc.Exists())
            FSS.Copy(refSrc, Path(path_dstprjdir.GetPath() + "/samples.ref"));

        I_Dir *idir_srcsmpdir =
            FileSystem::GetInstance()->Open(path_srcsmpdir.GetPath().c_str());
        if (idir_srcsmpdir) {
				idir_srcsmpdir->GetContent("*");
				idir_srcsmpdir->Sort();
				IteratorPtr<Path>it(idir_srcsmpdir->GetIterator());
				for (it->Begin();!it->IsDone();it->Next()) {
					Path &current=it->CurrentItem();
					if (current.IsFile()) {
						Path dstfile = Path((str_dstsmpdir+current.GetName()).c_str());
						Path srcfile = Path(current.GetPath());
						FSS.Copy(srcfile.GetPath(),dstfile.GetPath());
					}
				}
			}

		((ProjectView &)v).OnSaveAsProject((char*)str_dstprjdir.c_str());
		}
    }
}

static void LoadCallback(View &v,ModalView &dialog) {
    MixerService::GetInstance()->SetRenderMode(0);
    if (dialog.GetReturnCode()==MBL_YES) {
		((ProjectView &)v).OnLoadProject() ;
	}
} ;

static void QuitCallback(View &v,ModalView &dialog) {
    if (dialog.GetReturnCode()==MBL_YES) {
#if defined(__linux__)
        // trk2als: seguro: si algo se traba al salir, en 5 s el sistema cierra Chancho
        Trace::Log("SALIR", "confirmado");
        fflush(stdout);
        fsync(1);
        alarm(5);
#endif
    }
    MixerService::GetInstance()->SetRenderMode(0);
    if (dialog.GetReturnCode()==MBL_YES) {
		((ProjectView &)v).OnQuit() ;
	}
} ;

static void PurgeCallback(View &v,ModalView &dialog) {
	((ProjectView &)v).OnPurgeInstruments(dialog.GetReturnCode()==MBL_YES) ;
} ;

// trk2als: los nombres de los archivos <dir>/*<ext> (sin los ocultos), en orden;
// primero va "first" (lo que trae Chancho de fábrica)
static int listNames(const char *dir, const char *ext, const char *first, char **names, int max) {
    int n = 0;
    names[n++] = strdup(first);
    Path root(dir);
    I_Dir *d = FileSystem::GetInstance()->Open(root.GetPath().c_str());
    if (!d) return n;
    std::string mask = std::string("*") + ext;
    d->GetContent((char *)mask.c_str());
    std::vector<std::string> found;
    size_t el = strlen(ext);
    IteratorPtr<Path> it(d->GetIterator());
    for (it->Begin(); !it->IsDone(); it->Next()) {
        std::string nm = it->CurrentItem().GetName();
        // fuera los ocultos (los "._algo" que deja macOS al copiar)
        if (nm.size() > el && nm[0] != '.' && nm.substr(nm.size() - el) == ext) {
            nm = nm.substr(0, nm.size() - el);
            if (nm != first) found.push_back(nm);
        }
    }
    delete d;
    std::sort(found.begin(), found.end());
    for (size_t i = 0; i < found.size() && n < max; i++) names[n++] = strdup(found[i].c_str());
    return n;
}

static int indexOf(const char *cur, char **names, int n) {
    for (int i = 0; cur && i < n; i++)
        if (!strcmp(cur, names[i])) return i;
    return 0;
}

ProjectView::ProjectView(GUIWindow &w,ViewData *data):FieldView(w,data) {
    msgAt_ = 0;

    lastClock_ = 0;
    lastTick_ = 0;

	project_=data->project_ ;

	// trk2als: el Proyecto como tablero (ver drawBoard). Los campos siguen
	// haciendo el trabajo (editar, acciones); sus posiciones son lógicas,
	// para que las flechas se muevan por el tablero.
	Variable *v=project_->FindVariable(VAR_TEMPO) ;
	GUIPoint position(1, 3);
    UITempoField *f = new UITempoField(ACTION_TEMPO_CHANGED, position, *v,
                                       "%d", 20, 999, 1, 10);   // trk2als: como Live (20 a 999)
    T_SimpleList<UIField>::Insert(f) ;
	f->AddObserver(*this) ;
	tempoField_=f ;

    // trk2als: "tres protagonistas": arriba tempo | escala (nota, escala) |
    // Link (modo, desfase), todo en el renglón 3 (‹› recorre los tres
    // cuadros); abajo ocho fichas y los botones
    v = project_->FindVariable(VAR_SCALEROOT);
    if (v->GetInt() < 0) v->SetInt(0);
    position = GUIPoint(12, 3);
    rootField_ = new UIIntVarField(position, *v, "%s", 0, 11, 1, 12);
    T_SimpleList<UIField>::Insert(rootField_);

    v = project_->FindVariable(VAR_SCALE);
    if (v->GetInt() < 0) v->SetInt(0);
    position = GUIPoint(16, 3);
    scaleField_ = new UIIntVarField(position, *v, "%s", 0, scaleCount - 1, 1, 10);
    T_SimpleList<UIField>::Insert(scaleField_);

    v = project_->FindVariable(VAR_LINK);
    position = GUIPoint(28, 3);
    linkField_ = new UIIntVarField(position, *v, "%s", 0, 2, 1, 1);
    T_SimpleList<UIField>::Insert(linkField_);

    v = project_->FindVariable(VAR_LINKOFS);
    position = GUIPoint(32, 3);
    ofsField_ = new UIIntVarField(position, *v, "%d", -250, 250, 5, 25);
    T_SimpleList<UIField>::Insert(ofsField_);

    // las fichas
    struct Chip { FourCC var; int x, y, min, max, xo, yo; };
    const Chip chips[CHIPS] = {
        {VAR_MASTERVOL, 1, 6, 10, 100, 1, 10},  {VAR_PREGAIN, 10, 6, 10, 200, 1, 10},
        {VAR_QUANTIZE, 19, 6, 0, 100, 5, 25},   {VAR_SWING, 28, 6, 50, 75, 1, 5},   // trk2als (el softclip va al mixer)
        {VAR_MIDIDEVICE, 1, 7, 0, 0, 1, 1},     {VAR_METRONOME, 10, 7, 0, 1, 1, 1},
        {VAR_TRANSPOSE, 19, 7, -48, 48, 1, 12}, {VAR_FOLD, 28, 7, 0, 1, 1, 1},
        {VAR_FOLLOW, 1, 8, 0, 1, 1, 1},   // trk2als: la tercera fila (aquí van entrando los ajustes nuevos)
        {VAR_FOLLOW, 10, 8, 0, 0, 1, 1},  // el tema (su variable es themeVar_)
        {VAR_FOLLOW, 19, 8, 0, 0, 1, 1},  // la fuente (fontVar_)
    };
    // trk2als: la ficha 4 (era la salida MIDI de LGPT, que aquí no hay) es
    // la latencia: baja 256/2, media 512/2, alta 512/4 (bloque / reserva)
    {
        static char *latNames[3] = {(char *)"baja", (char *)"media", (char *)"alta"};
        Config *cfg = Config::GetInstance();
        const char *bs = cfg->GetValue("AUDIOBUFFERSIZE"), *pb = cfg->GetValue("AUDIOPREBUFFERCOUNT");
        int b = bs ? atoi(bs) : 512, p = pb ? atoi(pb) : 4;
        latLast_ = b <= 256 ? 0 : (p <= 2 ? 1 : 2);
        latVar_ = new Variable("latencia", 0, latNames, 3, latLast_);
    }
    // trk2als: los temas (lavanda = config.xml) y las fuentes (dejavu = la de siempre)
    themeCount_ = listNames("bin:temas", ".xml", "lavanda", themeNames_, 32);
    themeLast_ = indexOf(Config::GetInstance()->GetValue("THEME"), themeNames_, themeCount_);
    themeVar_ = new Variable("tema", 0, themeNames_, themeCount_, themeLast_);
    fontCount_ = listNames("bin:fuentes", ".fnt", "dejavu", fontNames_, 32);
    fontLast_ = indexOf(Config::GetInstance()->GetValue("FONT"), fontNames_, fontCount_);
    fontVar_ = new Variable("fuente", 0, fontNames_, fontCount_, fontLast_);
    for (int k = 0; k < CHIPS; k++) {
        v = (k == 4) ? latVar_ : (k == 9) ? themeVar_ : (k == 10) ? fontVar_ : project_->FindVariable(chips[k].var);
        NAssert(v);
        int mx = k == 4 ? 2 : k == 9 ? themeCount_ - 1 : k == 10 ? fontCount_ - 1 : chips[k].max;
        position = GUIPoint(chips[k].x, chips[k].y);
        UIIntVarField *cf = new UIIntVarField(position, *v, "%s", chips[k].min, mx, chips[k].xo, chips[k].yo);
        chipField_[k] = cf;
        T_SimpleList<UIField>::Insert(cf);
    }

    // la barra de botones
    struct Btn { const char *name; FourCC action; int x; };
    const Btn btns[7] = {{"CARGAR", ACTION_LOAD, 1}, {"GUARDAR", ACTION_SAVE, 8},
                         {"GUARDAR COMO", ACTION_SAVE_AS, 16}, {"RECOPILAR", ACTION_COLLECT, 23},
                         {"LIMPIAR", ACTION_PURGE_INSTRUMENT, 27},
                         {"WEB", ACTION_WEB, 31}, {"SALIR", ACTION_QUIT, 34}};
    for (int k = 0; k < 7; k++) {
        position = GUIPoint(btns[k].x, 9);
        UIActionField *a = new UIActionField(btns[k].name, btns[k].action, position);
        a->AddObserver(*this);
        T_SimpleList<UIField>::Insert(a);
        btnField_[k] = a;
        btnName_[k] = btns[k].name;
    }
    SetFocus(tempoField_);
    ctlOpen_ = false;
    portsOpen_ = false;
    portRow_ = portCol_ = 0;
    btOpen_ = false;
    btRow_ = 0;
    ctlRow_ = 0;
    ctlFlash_ = -1;
    ctlFlashAt_ = 0;
    buildMenu();
}

ProjectView::~ProjectView() {
}

void ProjectView::ProcessButtonMask(unsigned short mask,bool pressed) {

    if (!pressed)
        return;

    // trk2als: el menú (como las Settings de Live); con R/L/Select, lo de siempre
    bool menu = SupportsShapes() && !(mask & (EPBM_R | EPBM_L | EPBM_SELECT | EPBM_START));
    if (menu && ctlOpen_) { ctlInput(mask); return; }
    if (menu && portsOpen_) { portsInput(mask); return; }
    if (!menu && portsOpen_) { portsOpen_ = false; btOpen_ = false; }
    if (!menu && ctlOpen_) { ctlOpen_ = false; MidiMap::Learn(-1); }
    if (menu) menuInput(mask);
    else FieldView::ProcessButtonMask(mask);

    // trk2als: la latencia cambió: a config.xml (al reiniciar toma efecto)
    if (latVar_ && latVar_->GetInt() != latLast_) {
        latLast_ = latVar_->GetInt();
        static const char *bsz[3] = {"256", "512", "512"}, *pre[3] = {"2", "2", "4"};   // baja: 2 de reserva (con 1, clicks sueltos)
        Config *cfg = Config::GetInstance();
        bool ok = cfg->SetPersistent("AUDIOBUFFERSIZE", bsz[latLast_]) &&
                  cfg->SetPersistent("AUDIOPREBUFFERCOUNT", pre[latLast_]);
        notify(ok ? "Latencia guardada: reinicia Chancho" : "No se pudo guardar la latencia");
    }

    // trk2als: el tema cambió: se aplica ya y queda en config.xml
    if (themeVar_ && themeVar_->GetInt() != themeLast_) {
        themeLast_ = themeVar_->GetInt();
        const char *name = themeNames_[themeLast_];
        Config *cfg = Config::GetInstance();
        cfg->ApplyTheme(name);
        cfg->SetPersistent("THEME", name);
        ((AppWindow &)w_).ReloadTheme();
        isDirty_ = true;
    }
    if (fontVar_ && fontVar_->GetInt() != fontLast_) {
        fontLast_ = fontVar_->GetInt();
        const char *name = fontNames_[fontLast_];
        Config *cfg = Config::GetInstance();
        cfg->Set("FONT", name);
        cfg->SetPersistent("FONT", name);
        Config::Touch();
        ((AppWindow &)w_).ReloadTheme();
        isDirty_ = true;
    }

    if (mask & EPBM_R) {
        if (mask&EPBM_DOWN) {
			ViewType vt=VT_SONG;
			ViewEvent ve(VET_SWITCH_VIEW,&vt) ;
			SetChanged();
            NotifyObservers(&ve);
        }
    } else {
        if (mask&EPBM_START) {
            Player *player = Player::GetInstance();

            int renderMode = viewData_->renderMode_;
			if (renderMode > 0 && !player->IsRunning()) {
				viewData_->isRendering_ = true;
				notify("Rendering started!");
			} else if (viewData_->isRendering_ && player->IsRunning()) {
				viewData_->isRendering_ = false;
				notify("Rendering done!");
			}

			player->OnStartButton(PM_SONG,viewData_->songX_,false,viewData_->songX_) ;
		}
    };
} ;

void ProjectView::DrawView() {

    Clear() ;

    // trk2als: el tablero, todo con figuras
    if (drawTopBar(-1, "")) {
        drawMenu();
    } else {
        GUITextProperties props ;
        GUIPoint pos=GetTitlePosition() ;
        char projectString[80] ;
        sprintf(projectString, "Project (Build %s.%s.%s)", PROJECT_NUMBER,
                PROJECT_RELEASE, BUILD_COUNT);
        SetColor(CD_NORMAL);
        DrawString(pos._x,pos._y,projectString,props) ;
        FieldView::Redraw();
    }
    drawMap();

    int currentMode = project_->GetRenderMode();
    if ((viewData_->renderMode_ != currentMode) && !MixerService::GetInstance()->IsRendering()) {
        // Mode changed
        if (currentMode > 0 && viewData_->renderMode_ == 0) {
            notify("Rendering on, press start");
        } else if (currentMode == 0 && viewData_->renderMode_ > 0) {
            notify("Rendering off");
        }
        viewData_->renderMode_ = currentMode;
        MixerService::GetInstance()->SetRenderMode(currentMode);
    }

    View::EnableNotification();
} ;

void ProjectView::Update(Observable &,I_ObservableData *data) {

	if (!hasFocus_) {
		return ;
	}

# ifdef _64BIT
	int fourcc=*((int*)data);
#else
    int fourcc = (unsigned int)data;
#endif

    UIField *focus = GetFocus();
    if (fourcc!= ACTION_TEMPO_CHANGED) {
		// trk2als: el tablero no dibuja los campos en la rejilla
	} else {
		focus=tempoField_ ;
	}
    Player *player = Player::GetInstance();
    switch (fourcc) {
		case ACTION_PURGE:
			project_->Purge() ;
			break ;
		case ACTION_PURGE_INSTRUMENT:
		{
            MessageBox *mb = new MessageBox(
                *this, "¿Limpiar los samples?\nSe borran los que\nno tienen instrumento",
                MBBF_YES | MBBF_NO);
            mb->Label(MBL_YES, "Limpiar");
            DoModal(mb,PurgeCallback) ;
			break ;
		}
        case ACTION_COLLECT: {   // trk2als: copiar al proyecto lo que usa de fuera, y guardar
            SamplePool *pool = SamplePool::GetInstance();
            int refs = pool->ReferenceCount();
            if (refs == 0) {
                notify("Todo está en el proyecto");
                break;
            }
            MixerService *ms = MixerService::GetInstance();
            int held = ms->ReleaseAll();   // copiar tarda: el audio sigue
            int n = pool->Collect();
            ms->Reacquire(held);
            MixerService::GetInstance()->SetRenderMode(0);
            PersistencyService::GetInstance()->Save();
            char m[64];
            if (n == refs) snprintf(m, sizeof(m), "Recopilado y guardado: %d samples", n);
            else snprintf(m, sizeof(m), "Recopilados %d de %d (ver log)", n, refs);
            notify(m);
            break;
        }
        case ACTION_SAVE: {
            MixerService::GetInstance()->SetRenderMode(0);
            PersistencyService *service = PersistencyService::GetInstance();
            service->Save();
            notify("Proyecto guardado");   // trk2als: que se note
            break;
        }
        case ACTION_SAVE_AS: {
            PersistencyService *service = PersistencyService::GetInstance();
            service->Save("project:lgptsav_tmp.dat");
            NewProjectDialog *mb = new NewProjectDialog(*this, "root:");
            DoModal(mb, SaveAsProjectCallback);
            break;
        }
        case ACTION_EXPORT_LIVE: {
            // Guarda y llama al convertidor lgpt2als.py (repo trk2als).
            // config.xml: <TRK2ALS_DIR value="/ruta/a/trk2als/tracker"/>
            const char *dir = Config::GetInstance()->GetValue("TRK2ALS_DIR");
            if (!dir) {
                notify("Set TRK2ALS_DIR in config.xml");
                break;
            }
            MixerService::GetInstance()->SetRenderMode(0);
            PersistencyService::GetInstance()->Save();

            std::string prj = Path("project:").GetPath();
            while (!prj.empty() && prj[prj.size() - 1] == '/')
                prj.erase(prj.size() - 1);
            std::string name = prj.substr(prj.find_last_of('/') + 1);
            name = ProjectNiceName(name);
            std::string root = Path("root:").GetPath();
            while (!root.empty() && root[root.size() - 1] == '/')
                root.erase(root.size() - 1);
            std::string outDir = root + "/LiveExports/" + name + " Project";
            std::string log = root + "/LiveExports/export.log";
            std::string cmd = "mkdir -p '" + outDir + "' && python3 '" +
                              std::string(dir) + "/lgpt2als.py' '" + prj +
                              "' '" + std::string(dir) + "/plantilla.als' '" +
                              outDir + "/" + name + ".als' > '" + log +
                              "' 2>&1";
            Trace::Log("ProjectView", "Export Live: %s", cmd.c_str());
            int rc = system(cmd.c_str());
            notify(rc == 0 ? "Live set exported!"
                                          : "Export failed, see export.log");
            break;
        }
        case ACTION_LOAD: {
            MessageBox *mb = new MessageBox(*this, "", MBBF_YES | MBBF_NO);
            mb->Title("¿Cargar nuevo proyecto\ny perder los cambios?")
                .Label(MBL_YES, "Ok").Label(MBL_NO, "Volver");
            DoModal(mb, LoadCallback);
            break;
        }
        case ACTION_QUIT: {
            // trk2als: con sabor de aquí
            MessageBox *mb = new MessageBox(
                *this, "", MBBF_YES | MBBF_NO);
            mb->Title("¿Salir y perder la fe?").Label(MBL_YES, "Salir").Label(MBL_NO, "Me quedo");
            DoModal(mb, QuitCallback);
            break;
        }
        case ACTION_TEMPO_CHANGED:
			break ;
#ifdef WEBSERVER
        case ACTION_WEB: {   // trk2als: prende / apaga chancho.local
            WebServer *web = WebServer::GetInstance();
            if (!web->Allowed()) {
                notify("WEB apagado en config.xml");
                break;
            }
            web->Toggle();
            notify(web->IsRunning() ? "chancho.local prendido" : "chancho.local apagado");
            isDirty_ = true;
            break;
        }
#endif
		default:
			NInvalid ;
			break ;
	} ;
    focus->Draw(w_) ;
	isDirty_=true ;
} ;

void ProjectView::OnPurgeInstruments(bool removeFromDisk) {
	project_->PurgeInstruments(removeFromDisk) ;
} ;

void ProjectView::OnLoadProject() {
	ViewEvent ve(VET_QUIT_PROJECT) ;
	SetChanged();
	NotifyObservers(&ve) ;
} ;

void ProjectView::OnSaveAsProject(char * data) {
        ViewEvent ve(VET_SAVEAS_PROJECT,data) ;
	SetChanged();
	NotifyObservers(&ve) ;
} ;

void ProjectView::OnQuit() {
	ViewEvent ve(VET_QUIT_APP) ;
	SetChanged();
	NotifyObservers(&ve) ;
} ;

/************************************************************
 trk2als: el tablero
 ************************************************************/

void ProjectView::drawBoard() {
    GUIColor bg = ColorOf(CD_BACKGROUND);
    GUIColor fg = ColorOf(CD_NORMAL);
    GUIColor acc = ColorOf(CD_HILITE2);
    GUIColor card = Mix(bg, fg, 7);
    GUIColor rule = Mix(bg, fg, 16);
    GUIColor dim = Mix(bg, fg, 50);
    UIField *focus = GetFocus();
    char b[48];

    // los tres protagonistas
    // (la escala, más ancha: sus nombres son largos)
    const int TY = 46, TH = 120, TW = 150, EW = 264;
    // tempo
    bool fT = focus == tempoField_;
    FillRect(24, TY, TW, TH, card, 8);
    if (fT) FrameRect(24, TY, TW, TH, acc, 8, 3);
    DrawText(36, TY + 12, "TEMPO", acc, 0);
    snprintf(b, sizeof(b), "%d", project_->GetTempo());
    DrawText(36, TY + 46, b, fg, 2);
    DrawText(36 + 24 * (int)strlen(b) + 8, TY + 62, "bpm", dim, 0);
    if (fT) DrawText(36, TY + 98, "A+<> 1  A+^v 10", dim, 0);

    // escala: nota y escala (‹›)
    bool fS = focus == rootField_ || focus == scaleField_;
    int ex = 24 + TW + 14;
    FillRect(ex, TY, EW, TH, card, 8);
    if (fS) FrameRect(ex, TY, EW, TH, acc, 8, 3);
    DrawText(ex + 12, TY + 12, "ESCALA", acc, 0);
    std::string root = project_->FindVariable(VAR_SCALEROOT)->GetString();
    std::string scale = project_->FindVariable(VAR_SCALE)->GetString();
    int rw = 24 * (int)root.size();
    if (focus == rootField_) FillRect(ex + 6, TY + 40, rw + 12, 44, acc, 4);
    DrawText(ex + 12, TY + 46, root.c_str(), focus == rootField_ ? bg : fg, 2);
    int sx = ex + 12 + rw + 12;
    // el nombre al lado de la nota; si no cabe, en dos renglones (y si aún
    // así no cabe, se corta con ..)
    int room = (ex + EW - 12 - sx) / 16;
    std::string l1 = scale, l2;
    if ((int)scale.size() > room) {
        size_t sp = scale.rfind(' ', room);
        if (sp == std::string::npos) sp = scale.find(' ');
        if (sp != std::string::npos) { l1 = scale.substr(0, sp); l2 = scale.substr(sp + 1); }
        if ((int)l1.size() > room) l1 = l1.substr(0, room - 2) + "..";
        if ((int)l2.size() > room) l2 = l2.substr(0, room - 2) + "..";
    }
    int lw = 16 * (int)(l1.size() > l2.size() ? l1.size() : l2.size());
    bool fSc = focus == scaleField_;
    if (l2.empty()) {
        if (fSc) FillRect(sx - 6, TY + 52, lw + 12, 26, acc, 4);
        DrawText(sx, TY + 57, l1.c_str(), fSc ? bg : fg, 1);
    } else {
        if (fSc) FillRect(sx - 6, TY + 42, lw + 12, 44, acc, 4);
        DrawText(sx, TY + 46, l1.c_str(), fSc ? bg : fg, 1);
        DrawText(sx, TY + 66, l2.c_str(), fSc ? bg : fg, 1);
    }
    if (fS) DrawText(ex + 12, TY + 98, "<> elige  A+<> cambia", dim, 0);

    // Link: el modo y el desfase (‹›)
    bool fL = focus == linkField_, fO = focus == ofsField_;
    int lx = ex + EW + 14;
    FillRect(lx, TY, TW, TH, card, 8);
    if (fL || fO) FrameRect(lx, TY, TW, TH, acc, 8, 3);
    DrawText(lx + 12, TY + 12, "ABLETON LINK", acc, 0);
    int lm = project_->FindVariable(VAR_LINK)->GetInt();
    const char *lmode = lm == 0 ? "no" : lm == 1 ? "sí" : "sí+play";
    if (fL) FillRect(lx + 6, TY + 40, (lm == 2 ? 16 : 24) * TextLen(lmode) + 12, 44, acc, 4);
    DrawText(lx + 12, TY + 46, lmode, fL ? bg : fg, lm == 2 ? 1 : 2);
    snprintf(b, sizeof(b), "desfase %+d ms", project_->FindVariable(VAR_LINKOFS)->GetInt());
    if (fO) FillRect(lx + 6, TY + 92, 8 * (int)strlen(b) + 12, 18, acc, 3);
    DrawText(lx + 12, TY + 95, b, fO ? bg : dim, 0);
    if (fO) DrawText(lx + 12, TY + 76, "+ si va atrasado", dim, 0);

    // fichas
    static const char *chipName[CHIPS] = {"VOLUMEN", "DRIVE", "CUANTIZAR", "SWING", "LATENCIA", "METRÓNOMO", "TRANSP", "FOLD", "FOLLOW", "TEMA", "FUENTE"};
    for (int k = 0; k < CHIPS; k++) {
        // trk2als: tres filas (más bajitas) para que quepan los ajustes nuevos
        int x = 24 + (k % 4) * 150, y = 176 + (k / 4) * 58;
        int cw = 142, ch = 52;
        bool f = focus == chipField_[k];
        FillRect(x, y, cw, ch, card, 6);
        if (f) FrameRect(x, y, cw, ch, acc, 6, 3);
        DrawText(x + 12, y + 6, chipName[k], acc, 0);
        Variable *v = &((UIIntVarField *)chipField_[k])->GetVariable();
        std::string val;
        if (k == 6) { snprintf(b, sizeof(b), "%+d", v->GetInt()); val = b; }   // transponer
        else if (k == 3 && v->GetInt() <= 50) val = "no";   // swing apagado (parejo)
        else if (k == 2 || k == 3) { snprintf(b, sizeof(b), "%d%%", v->GetInt()); val = b; }   // cuantizar, swing
        else if (k == 7 || k == 8) val = v->GetInt() ? "sí" : "no";              // fold, follow
        else if (v->GetType() == Variable::INT) { snprintf(b, sizeof(b), "%d", v->GetInt()); val = b; }
        else val = v->GetString() ? v->GetString() : "--";
        if (val == "off") val = "no";
        if (val == "on") val = "sí";
        if (val.empty() || val == "(null)") val = "--";
        if (val.size() > (k >= 9 ? 8u : 7u)) val = val.substr(0, k >= 9 ? 8 : 7);
        DrawText(x + 12, y + 24, val.c_str(), fg, 1);
    }

    // botones
    // repartidos de orilla a orilla
    int bw[7], total = 0;
    for (int k = 0; k < 7; k++) { bw[k] = 8 * (int)strlen(btnName_[k]) + 22; total += bw[k]; }
    int gap = (592 - total) / 6;
    int x = 24;
    for (int k = 0; k < 7; k++) {
        int w = bw[k];
        bool f = focus == btnField_[k];
        bool webOn = false;
#ifdef WEBSERVER
        webOn = k == 5 && WebServer::GetInstance()->IsRunning();
#endif
        if (f) FillRect(x, 356, w, 42, acc, 6);
        else if (webOn) FillRect(x, 356, w, 42, Mix(bg, acc, 35), 6);   // prendido
        else FrameRect(x, 356, w, 42, rule, 6, 2);
        DrawText(x + 11, 371, btnName_[k], f ? bg : (k == 6 ? dim : fg), 0);
        x += w + gap;
    }

    // el aviso de lo que acaba de pasar (guardar, recopilar...), en el espacio de abajo
    if (!msg_.empty()) {   // letras blancas, como los avisos de la Session
        std::string m = msg_;
        if (m.size() > 36) m = m.substr(0, 36);
        DrawText(28, 414, m.c_str(), fg, 1);
    }

    snprintf(b, sizeof(b), "Chancho 6 - %s.%s.%s", PROJECT_NUMBER, PROJECT_RELEASE, BUILD_COUNT);
    DrawText(24, 452, b, Mix(bg, fg, 30), 0);
#ifdef WEBSERVER
    // chancho.local: dónde abrirlo desde la compu o el celular
    std::string addr = WebServer::GetInstance()->Address();
    if (!addr.empty()) {
        DrawText(616 - 8 * (int)addr.size(), 452, addr.c_str(), acc, 0);
    }
#endif
}

// dígitos de tablero (siete segmentos redondeados), nítidos a cualquier alto
void ProjectView::drawBigNumber(int x, int y, const char *txt, int h, GUIColor c) {
    static const unsigned char seg[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
    int t = h / 8;                 // grosor
    int w = h * 6 / 10;            // ancho de un dígito
    int r = t / 2;
    int mid = (h - t) / 2;
    for (const char *p = txt; *p; p++) {
        if (*p < '0' || *p > '9') { x += w / 2; continue; }
        unsigned char m = seg[*p - '0'];
        int hl = w - 2 * t + 2;    // largo de las horizontales
        int vl = mid - t + 2;      // largo de las verticales
        if (m & 0x01) FillRect(x + t - 1, y, hl, t, c, r);                 // a
        if (m & 0x02) FillRect(x + w - t, y + t - 1, t, vl, c, r);         // b
        if (m & 0x04) FillRect(x + w - t, y + mid + t - 1, t, vl, c, r);   // c
        if (m & 0x08) FillRect(x + t - 1, y + h - t, hl, t, c, r);         // d
        if (m & 0x10) FillRect(x, y + mid + t - 1, t, vl, c, r);           // e
        if (m & 0x20) FillRect(x, y + t - 1, t, vl, c, r);                 // f
        if (m & 0x40) FillRect(x + t - 1, y + mid, hl, t, c, r);           // g
        x += w + t + 2;
    }
}

// trk2als: aviso abajo (con figuras); sin figuras, el de siempre arriba
void ProjectView::notify(const char *msg) {
    // trk2als: abajo, como en todas las pantallas
    View::SetNotification(msg);
    return;
    if (!SupportsShapes()) {
        View::SetNotification(msg);
        return;
    }
    msg_ = msg ? msg : "";
    msgAt_ = SDL_GetTicks();
    isDirty_ = true;
#ifdef SDL2
    // para que se borre solo aunque no se toque nada
    struct W { static Uint32 wake(Uint32, void *) {
        SDL_Event e; memset(&e, 0, sizeof(e));
        e.type = SDL_WINDOWEVENT; e.window.event = SDL_WINDOWEVENT_EXPOSED;
        SDL_PushEvent(&e); return 0; } };
    SDL_AddTimer(2100, W::wake, 0);
#endif
}

void ProjectView::ShowAudio() {
    mSec_i_ = 3;
    mCol_ = 1;
    for (int i = 0; i < mCount_[3]; i++) if (mItem_[3][i].kind == MK_AUDIOOUT) mItem_i_[3] = i;
    isDirty_ = true;
}

bool ProjectView::Tick() {
    // trk2als: si el tempo cambió desde afuera (Link), el número grande también
    static int shownTempo = -1;
    int t = project_ ? project_->GetTempo() : -1;
    if (t != shownTempo) {
        shownTempo = t;
        return true;
    }
    if (ctlOpen_ && (MidiMap::Learning() >= 0 || ctlFlash_ >= 0)) {   // parpadea / se apaga la marca
        static unsigned long last = 0;
        unsigned long t = SDL_GetTicks();
        if (ctlFlash_ >= 0 && t - ctlFlashAt_ > 500) ctlFlash_ = -1;
        if (t - last >= 250) { last = t; return true; }
    }
    if (portsOpen_) {   // trk2als: lo que se conecta y desconecta, a la vista
        static unsigned long lastP = 0;
        unsigned long t = SDL_GetTicks();
        if (t - lastP >= 500) { lastP = t; return true; }
    }
    if (!msg_.empty() && SDL_GetTicks() - msgAt_ >= 2000) {
        msg_.clear();
        return true;
    }
    return false;
}


/************************************************************
 trk2als: el Proyecto como las Settings de Live
 ************************************************************/

void ProjectView::buildMenu() {
    static const char *secs[MSECS] = {"Canción", "Pantalla", "Tema", "Audio", "Link",
                                      "Tempo y MIDI", "Archivos", "Grabar/warp", "Ayuda", "Proyecto"};
    for (int s = 0; s < MSECS; s++) { mSec_[s] = secs[s]; mCount_[s] = 0; mItem_i_[s] = 0; }
    mSec_i_ = 0; mCol_ = 0;
    struct Add {
        ProjectView *pv;
        void operator()(int s, const char *l, Variable *v, int kind, int mn, int mx, int sm, int bg, int act = 0) {
            if (pv->mCount_[s] >= MITEMS) return;
            if (kind == MK_VAR && !v) return;
            MItem &it = pv->mItem_[s][pv->mCount_[s]++];
            it.label = l; it.v = v; it.kind = kind; it.min = mn; it.max = mx;
            it.small = sm; it.big = bg; it.action = act;
        }
    } add = {this};
    Project *p = project_;
    add(0, "Tempo", p->FindVariable(VAR_TEMPO), MK_VAR, 20, 999, 1, 10);
    add(0, "Nota", p->FindVariable(VAR_SCALEROOT), MK_VAR, 0, 11, 1, 12);
    Variable *sc = p->FindVariable(VAR_SCALE);
    add(0, "Escala", sc, MK_VAR, 0, sc ? sc->GetListSize() - 1 : 0, 1, 10);
    add(0, "Swing", p->FindVariable(VAR_SWING), MK_VAR, 50, 75, 1, 5);
    add(0, "Cuantizar", p->FindVariable(VAR_QUANTIZE), MK_VAR, 0, 100, 5, 25);
    add(0, "Volumen", p->FindVariable(VAR_MASTERVOL), MK_VAR, 10, 100, 1, 10);
    add(0, "Drive", p->FindVariable(VAR_PREGAIN), MK_VAR, 10, 200, 1, 10);
    add(0, "Metrónomo", p->FindVariable(VAR_METRONOME), MK_VAR, 0, 1, 1, 1);
    add(1, "Follow", p->FindVariable(VAR_FOLLOW), MK_VAR, 0, 1, 1, 1);
    add(1, "Fold", p->FindVariable(VAR_FOLD), MK_VAR, 0, 1, 1, 1);
    add(1, "Escena siguiente", 0, MK_SCENENEXT, 0, 1, 1, 1);   // trk2als: al lanzar una escena, el cursor baja a la que sigue
    add(1, "Fuente", fontVar_, MK_VAR, 0, fontCount_ - 1, 1, 1);
    add(2, "Tema", themeVar_, MK_VAR, 0, themeCount_ - 1, 1, 1);
    add(3, "Latencia", latVar_, MK_VAR, 0, 2, 1, 1);
    add(3, "Entrada", 0, MK_AUDIOIN, 0, 1, 1, 1);   // trk2als: de dónde se graba (todos los proyectos)
    add(3, "Ganancia", 0, MK_AUDIOGAIN, -24, 24, 1, 6);   // trk2als: de la entrada (dB)
    add(3, "Limitador", 0, MK_LIMITER, 0, 1, 1, 1);   // trk2als: lo que rebasa, redondeado
    add(3, "Salida", 0, MK_AUDIOOUT, 0, 1, 1, 1);   // trk2als: por dónde suena
    add(3, "Monitoreo", 0, MK_MONITOR, 0, 1, 1, 1);   // trk2als: la entrada se oye en la pista de audio armada
    add(4, "Ableton Link", p->FindVariable(VAR_LINK), MK_VAR, 0, 2, 1, 1);
    add(4, "Desfase", p->FindVariable(VAR_LINKOFS), MK_VAR, -250, 250, 5, 25);
    add(5, "Transponer", p->FindVariable(VAR_TRANSPOSE), MK_VAR, -48, 48, 1, 12);
    add(5, "Grabar MIDI", 0, MK_RECBARS, 0, 4, 1, 1);   // trk2als: Y + Start en la Session: cuántos compases (o libre)
    add(5, "Puertos MIDI", 0, MK_PORTS, 0, 0, 0, 0);   // trk2als: los aparatos dados de alta: qué entra y qué sale (como en Live)
    add(5, "MIDI Map", 0, MK_CTRL, 0, 0, 0, 0);   // trk2als: grabar, play, perillas... desde el MIDI
    // (LP + pantalla salió del menú: se queda como esté en config.xml; vuelve
    // con las superficies, dentro de Puertos MIDI, después de la 1.0)
    add(5, "Palancas", 0, MK_STICKS, 0, 1, 1, 1);   // trk2als: regresan (Kaoss) o se quedan
    add(5, "Sensibilidad", 0, MK_STICKSENS, 10, 100, 5, 25);   // trk2als: de las palancas
#ifdef WEBSERVER
    add(6, "chancho.local", 0, MK_WEB, 0, 0, 0, 0, MAKE_FOURCC('W','E','B','!'));
#endif
    add(6, "Recopilar", 0, MK_ACTION, 0, 0, 0, 0, ACTION_COLLECT);
    add(6, "Limpiar sin usar", 0, MK_ACTION, 0, 0, 0, 0, ACTION_PURGE_INSTRUMENT);
    add(7, "Warp nuevos", 0, MK_WARP, 0, 1, 1, 1);
    // trk2als: los atajos dibujados en las cajas (para empezar; quien ya se los sabe, los apaga)
    add(8, "Atajos contextuales", 0, MK_HINTS, 0, 1, 1, 1);
    add(9, "Guardar", 0, MK_ACTION, 0, 0, 0, 0, ACTION_SAVE);
    add(9, "Guardar como", 0, MK_ACTION, 0, 0, 0, 0, ACTION_SAVE_AS);
    add(9, "Cargar canción", 0, MK_ACTION, 0, 0, 0, 0, ACTION_LOAD);
    add(9, "Salir", 0, MK_ACTION, 0, 0, 0, 0, ACTION_QUIT);
}

std::string ProjectView::menuValue(const MItem &it) {
    char b[48];
    if (it.kind == MK_WARP) {
        const char *lw = Config::GetInstance()->GetValue("LOOPWARP");
        return (lw && !strcasecmp(lw, "complex")) ? "complex" : "re-pitch";
    }
    if (it.kind == MK_SCENENEXT) {
        const char *sn = Config::GetInstance()->GetValue("SCENENEXT");
        return (sn && !strcasecmp(sn, "YES")) ? "sí" : "no";
    }
    if (it.kind == MK_STICKSENS) { snprintf(b, sizeof(b), "%d%%", chanchoStickSensPct()); return b; }
    if (it.kind == MK_CLOCK) return MidiOut::ClockOn() ? "sí" : "no";
    if (it.kind == MK_LPSCREEN) {
        const char *v = Config::GetInstance()->GetValue("LPSCREEN");
        return (v && !strcasecmp(v, "NO")) ? "aparte" : "juntos";
    }
    if (it.kind == MK_MIDIIN) {
        std::string n = MidiKeys::Input();
        return n.empty() ? "-" : n;
    }
    if (it.kind == MK_AUDIOIN) return AudioIO::InputName();
    if (it.kind == MK_AUDIOOUT) return AudioIO::OutputName();
    if (it.kind == MK_MONITOR) {
        int m = AudioIO::MonitorMode();
        return m == AudioIO::MON_NO ? "no" : m == AudioIO::MON_ALWAYS ? "entrada" : "pista armada";
    }
    if (it.kind == MK_AUDIOGAIN) { snprintf(b, sizeof(b), "%+d dB", AudioIO::InputGain()); return b; }
    if (it.kind == MK_LIMITER) return AudioIO::Limiter() ? "sí" : "no";
    if (it.kind == MK_PORTS) {
        std::vector<MidiKeys::Port> l;
        MidiKeys::Ports(l);
        int on = 0;
        for (size_t k = 0; k < l.size(); k++) if (l[k].inNow || l[k].outNow) on++;
        if (l.empty()) return "ninguno";
        snprintf(b, sizeof(b), "%d de %d", on, (int)l.size());
        return b;
    }
    if (it.kind == MK_CTRL) {
        int n = MidiMap::Count();
        if (!n) return "sin asignar";
        snprintf(b, sizeof(b), "%d de %d", n, (int)MidiMap::COUNT);
        return b;
    }
    if (it.kind == MK_RECBARS) {
        int n = MidiCapture::RecBars();
        if (n == 0) return "libre";
        snprintf(b, sizeof(b), "%d compas%s", n, n == 1 ? "" : "es");
        return b;
    }
    if (it.kind == MK_STICKS) {   // sin nada en config.xml: regresan
        const char *v = Config::GetInstance()->GetValue("PALANCAS");
        return (v && !strcasecmp(v, "QUEDAN")) ? "se quedan" : "regresan";
    }
    if (it.kind == MK_HINTS) {   // sin nada en config.xml: prendidos
        const char *h = Config::GetInstance()->GetValue("ATAJOS");
        return (h && !strcasecmp(h, "NO")) ? "no" : "sí";
    }
#ifdef WEBSERVER
    if (it.kind == MK_WEB) return WebServer::GetInstance()->IsRunning() ? "prendido" : "apagado";
#endif
    if (it.kind != MK_VAR || !it.v) return "";
    Variable *v = it.v;
    FourCC id = v->GetID();
    int n = v->GetInt();
    if (id == VAR_TEMPO) { snprintf(b, sizeof(b), "%d bpm", project_->GetTempo()); return b; }
    if (id == VAR_SWING) { if (n <= 50) return "no"; snprintf(b, sizeof(b), "%d%%", n); return b; }
    if (id == VAR_QUANTIZE) { snprintf(b, sizeof(b), "%d%%", n); return b; }
    if (id == VAR_TRANSPOSE) { snprintf(b, sizeof(b), "%+d", n); return b; }
    if (id == VAR_LINKOFS) { snprintf(b, sizeof(b), "%+d ms", n); return b; }
    if (id == VAR_LINK) return n == 0 ? "no" : n == 1 ? "sí" : "sí + play";
    if (id == VAR_METRONOME || id == VAR_FOLD || id == VAR_FOLLOW) return n ? "sí" : "no";
    if (v->GetType() == Variable::BOOL) return v->GetBool() ? "sí" : "no";
    if (v->GetType() == Variable::INT) { snprintf(b, sizeof(b), "%d", n); return b; }
    std::string s = v->GetString() ? v->GetString() : "--";
    if (s == "on") s = "sí";
    if (s == "off") s = "no";
    return s;
}

void ProjectView::menuChange(MItem &it, int delta) {
    if (it.kind == MK_WARP) {
        const char *lw = Config::GetInstance()->GetValue("LOOPWARP");
        bool cplx = lw && !strcasecmp(lw, "complex");
        Config::GetInstance()->SetPersistent("LOOPWARP", cplx ? "re-pitch" : "complex");
        isDirty_ = true;
        return;
    }
    if (it.kind == MK_HINTS) {   // se guarda en config.xml: vale para todos los proyectos
        const char *h = Config::GetInstance()->GetValue("ATAJOS");
        bool on = !(h && !strcasecmp(h, "NO"));
        Config::GetInstance()->SetPersistent("ATAJOS", on ? "NO" : "YES");
        isDirty_ = true;
        return;
    }
    if (it.kind == MK_MIDIIN) {   // el que sigue de los conectados (y el guardado, aunque no esté)
        std::vector<std::string> l;
        MidiKeys::Connected(l);
        std::string cur = MidiKeys::Input();
        bool has = false;
        for (size_t k = 0; k < l.size(); k++) if (l[k] == cur) has = true;
        if (!has && !cur.empty()) l.insert(l.begin(), cur);
        if (l.empty()) { notify("no hay nada conectado"); return; }
        int k = 0;
        while (k < (int)l.size() && l[k] != cur) k++;
        if (k == (int)l.size()) k = 0;
        else k = (k + (delta > 0 ? 1 : (int)l.size() - 1)) % (int)l.size();
        MidiKeys::SetInput(l[k]);
        isDirty_ = true;
        return;
    }
    if (it.kind == MK_AUDIOGAIN) {
        AudioIO::SetInputGain(AudioIO::InputGain() + delta);
        isDirty_ = true;
        return;
    }
    if (it.kind == MK_LIMITER) {
        AudioIO::SetLimiter(!AudioIO::Limiter());
        isDirty_ = true;
        return;
    }
    if (it.kind == MK_MONITOR) {
        AudioIO::SetMonitorMode((AudioIO::MonitorMode() + (delta > 0 ? 1 : 2)) % 3);   // no, pista armada, entrada
        isDirty_ = true;
        return;
    }
    if (it.kind == MK_AUDIOIN || it.kind == MK_AUDIOOUT) {   // trk2als: lo que hay conectado (y desactivado)
        bool in = it.kind == MK_AUDIOIN;
        std::vector<AudioIO::Dev> l;
        AudioIO::List(l);
        std::vector<std::string> ids, names;
        if (in) { ids.push_back(""); names.push_back("desactivado"); }
        for (size_t k = 0; k < l.size(); k++) {
            if (in ? !l[k].in : !l[k].out) continue;
            if (!in && l[k].console) continue;   // (la consola va primero, como "")
            ids.push_back(l[k].id);
        }
        if (!in) { ids.insert(ids.begin(), ""); ids.push_back("NO"); }
        std::string cur = in ? AudioIO::InputId() : AudioIO::OutputId();
        if (!in && !strcasecmp(cur.c_str(), "NO")) cur = "NO";
        int k = 0;
        while (k < (int)ids.size() && ids[k] != cur) k++;
        if (k == (int)ids.size()) k = 0;
        else k = (k + (delta > 0 ? 1 : (int)ids.size() - 1)) % (int)ids.size();
        if (in) AudioIO::SetInput(ids[k]);
        else AudioIO::SetOutput(ids[k]);
        isDirty_ = true;
        bool consoleMic = false;
        for (size_t q = 0; q < l.size(); q++) if (in && l[q].id == ids[k] && l[q].console) consoleMic = true;
        if (consoleMic) {   // trk2als: el micro de la consola: por la bocina se acopla
            MessageBox *mb = new MessageBox(*this, "Vas a usar el micrófono interno\nSi estás saliendo por bocinas,\nevita grabar.\nPrefiere usar audífonos.", MBBF_OK);
            mb->Label(MBL_OK, "De acuerdo");
            DoModal(mb);
        }
        return;
    }
    if (it.kind == MK_CLOCK) {   // se guarda en config.xml: vale para todos los proyectos
        MidiOut::SetClockOn(!MidiOut::ClockOn());
        isDirty_ = true;
        return;
    }
    if (it.kind == MK_RECBARS) {   // se guarda en config.xml: 1, 2, 4, 8, 16 compases
        static const int opts[6] = {1, 2, 4, 8, 16, 0};   // 0 = libre (hasta que lo cierres)
        int n = MidiCapture::RecBars(), k = 0;
        while (k < 5 && opts[k] != n) k++;
        k += delta > 0 ? 1 : -1;
        if (k < 0) k = 0;
        if (k > 5) k = 5;
        char b[8];
        snprintf(b, sizeof(b), "%d", opts[k]);
        Config::GetInstance()->SetPersistent("GRABAR", b);
        isDirty_ = true;
        return;
    }
    if (it.kind == MK_STICKSENS) {   // se guarda en config.xml: vale para todos los proyectos
        int n = chanchoStickSensPct() + delta;
        if (n < it.min) n = it.min;
        if (n > it.max) n = it.max;
        char b[8];
        snprintf(b, sizeof(b), "%d", n);
        Config::GetInstance()->SetPersistent("PALSENS", b);
        chanchoStickSens = n / 100.0f;
        isDirty_ = true;
        return;
    }
    if (it.kind == MK_STICKS) {   // se guarda en config.xml: vale para todos los proyectos
        const char *v = Config::GetInstance()->GetValue("PALANCAS");
        bool stay = v && !strcasecmp(v, "QUEDAN");
        Config::GetInstance()->SetPersistent("PALANCAS", stay ? "REGRESAN" : "QUEDAN");
        chanchoStickMode = stay ? 0 : 1;
        isDirty_ = true;
        return;
    }
    if (it.kind == MK_LPSCREEN) {   // config.xml (sin nada: juntos)
        const char *v = Config::GetInstance()->GetValue("LPSCREEN");
        bool apart = v && !strcasecmp(v, "NO");
        Config::GetInstance()->SetPersistent("LPSCREEN", apart ? "YES" : "NO");
        isDirty_ = true;
        return;
    }
    if (it.kind == MK_SCENENEXT) {   // se guarda en config.xml: vale para todos los proyectos
        const char *sn = Config::GetInstance()->GetValue("SCENENEXT");
        bool on = sn && !strcasecmp(sn, "YES");
        Config::GetInstance()->SetPersistent("SCENENEXT", on ? "NO" : "YES");
        isDirty_ = true;
        return;
    }
    if (it.kind != MK_VAR || !it.v) return;
    Variable *v = it.v;
    if (v->GetType() == Variable::BOOL) { v->SetBool(!v->GetBool()); isDirty_ = true; return; }
    int n = v->GetInt() + delta;
    if (n < it.min) n = it.min;
    if (n > it.max) n = it.max;
    v->SetInt(n);
    isDirty_ = true;
}

void ProjectView::menuAction(int fourcc) {
#ifdef WEBSERVER
    if (fourcc == MAKE_FOURCC('W','E','B','!')) {
        WebServer *web = WebServer::GetInstance();
        if (!web->Allowed()) { notify("WEB apagado en config.xml"); return; }
        web->Toggle();
        notify(web->IsRunning() ? "chancho.local prendido" : "chancho.local apagado");
        isDirty_ = true;
        return;
    }
#endif
    // las de siempre (guardar, recopilar...): el mismo camino que los botones
#ifdef _64BIT
    int fc = fourcc;
    Update(*this, (I_ObservableData *)&fc);
#else
    Update(*this, (I_ObservableData *)(uintptr_t)fourcc);
#endif
}

bool ProjectView::menuInput(unsigned short mask) {
    int s = mSec_i_;
    if (mCol_ == 0) {   // las secciones
        if (mask == EPBM_UP) mSec_i_ = (mSec_i_ + MSECS - 1) % MSECS;
        else if (mask == EPBM_DOWN) mSec_i_ = (mSec_i_ + 1) % MSECS;
        else if ((mask == EPBM_RIGHT || mask == EPBM_A) && mCount_[s] > 0) mCol_ = 1;
        else return false;
        isDirty_ = true;
        return true;
    }
    int &i = mItem_i_[s];
    MItem &it = mItem_[s][i];
    if (mask & EPBM_A) {   // A + flechas cambia; A solo hace la acción
        int d = 0;
        if (mask & EPBM_LEFT) d = -it.small;
        else if (mask & EPBM_RIGHT) d = it.small;
        else if (mask & EPBM_DOWN) d = -it.big;
        else if (mask & EPBM_UP) d = it.big;
        if (d) menuChange(it, d);
        else if (mask == EPBM_A) {
            if (it.kind == MK_CTRL) { ctlOpen_ = true; ctlRow_ = 0; MidiMap::Learn(-1); isDirty_ = true; }
            else if (it.kind == MK_PORTS) { portsOpen_ = true; btOpen_ = false; portRow_ = 0; portCol_ = 0; isDirty_ = true; }
            else if (it.kind == MK_ACTION || it.kind == MK_WEB) menuAction(it.action);
            else if (it.kind == MK_WARP || it.kind == MK_SCENENEXT || it.kind == MK_HINTS || it.kind == MK_STICKS || it.kind == MK_CLOCK || it.kind == MK_MIDIIN || it.kind == MK_LPSCREEN || it.kind == MK_AUDIOIN || it.kind == MK_AUDIOOUT || it.kind == MK_MONITOR || it.kind == MK_LIMITER) menuChange(it, 1);
        }
        return true;
    }
    if (mask == EPBM_UP) i = (i + mCount_[s] - 1) % mCount_[s];
    else if (mask == EPBM_DOWN) i = (i + 1) % mCount_[s];
    else if (mask == EPBM_LEFT || mask == EPBM_B) mCol_ = 0;
    else return false;
    isDirty_ = true;
    return true;
}

// trk2als: la página del controlador: ↑↓ la acción, A aprende (toca el
// control), B + A la borra, B o ← sale
void ProjectView::ctlInput(unsigned short mask) {
    isDirty_ = true;
    if ((mask & EPBM_B) && (mask & EPBM_A)) {
        MidiMap::Learn(-1);
        MidiMap::Clear(MidiMap::Order(ctlRow_));
        notify("borrado");
        return;
    }
    // trk2als: dos columnas de 8 (botones | perillas): arriba / abajo dentro
    // de la columna, izquierda / derecha cambia de columna
    const int B = MidiMap::BUTTONS;
    int col = ctlRow_ / B, row = ctlRow_ % B;
    if (mask == EPBM_UP) { ctlRow_ = col * B + (row + B - 1) % B; MidiMap::Learn(-1); }
    else if (mask == EPBM_DOWN) { ctlRow_ = col * B + (row + 1) % B; MidiMap::Learn(-1); }
    else if (mask == EPBM_RIGHT) { if (col == 0) ctlRow_ = B + row; MidiMap::Learn(-1); }
    else if (mask == EPBM_LEFT && col == 1 && MidiMap::Learning() < 0) { ctlRow_ = row; }
    else if (mask == EPBM_A) {
        int a = MidiMap::Order(ctlRow_);
        MidiMap::Learn(MidiMap::Learning() == a ? -1 : a);
    }
    else if (mask == EPBM_LEFT || mask == EPBM_B) {
        if (MidiMap::Learning() >= 0) MidiMap::Learn(-1);
        else ctlOpen_ = false;
    }
}


/************************************************************
 trk2als: Puertos MIDI, como en Live. Un renglón por cada entrada y cada
 salida de los aparatos dados de alta (los que se han conectado alguna vez).
 Entrada: PISTA (toca notas) y MAPEO (sus controles aprenden acciones).
 Salida: PISTA (lo que mandan las pistas) y SYNC (el reloj). Arriba / abajo
 el renglón, < > la casilla, A la prende o apaga, B + A olvida el aparato
 (si no está conectado), B sale
 ************************************************************/
struct PortRow { std::string name; bool out, now, bt; int flags; };
static void portRows(std::vector<PortRow> &rows) {
    rows.clear();
    std::vector<MidiKeys::Port> l;
    MidiKeys::Ports(l);
    for (int pass = 0; pass < 2; pass++)
        for (size_t k = 0; k < l.size(); k++) {
            if (!(l[k].flags & (pass ? MidiKeys::P_HAS_OUT : MidiKeys::P_HAS_IN))) continue;
            PortRow r;
            r.name = l[k].name;
            r.out = pass == 1;
            r.now = pass ? l[k].outNow : l[k].inNow;
            r.bt = (l[k].flags & MidiKeys::P_BT) != 0;
            r.flags = l[k].flags;
            rows.push_back(r);
        }
}
// la bandera de cada casilla (0 PISTA, 1 SYNC, 2 MAPEO); 0 = no aplica
static int portBit(bool out, int col) {
    if (col == 0) return out ? MidiKeys::P_OUT_PISTA : MidiKeys::P_IN_PISTA;
    if (col == 1) return out ? MidiKeys::P_OUT_SYNC : 0;
    return out ? 0 : MidiKeys::P_IN_MAPEO;
}

void ProjectView::portsInput(unsigned short mask) {
    isDirty_ = true;
    if (btOpen_) { btInput(mask); return; }
    std::vector<PortRow> rows;
    portRows(rows);
    int n = (int)rows.size();   // (el renglón n: + Buscar por Bluetooth)
    if (portRow_ > n) portRow_ = n;
    if (mask == EPBM_B) { portsOpen_ = false; return; }
    if (portRow_ == n) {
        if (mask == EPBM_UP && n) portRow_ = n - 1;
        else if (mask == EPBM_DOWN) portRow_ = 0;
        else if (mask == EPBM_LEFT) portsOpen_ = false;
        else if (mask == EPBM_A) { btOpen_ = true; btRow_ = 0; MidiKeys::BtSearch(); }
        return;
    }
    const PortRow &r = rows[portRow_];
    if ((mask & EPBM_B) && (mask & EPBM_A)) {
        if (MidiKeys::ForgetPort(r.name)) notify((r.name + " olvidado").c_str());
        else notify("está conectado: desconéctalo primero");
        return;
    }
    if (mask == EPBM_UP) portRow_ = (portRow_ + n) % (n + 1);
    else if (mask == EPBM_DOWN) portRow_ = portRow_ + 1;
    else if (mask == EPBM_LEFT || mask == EPBM_RIGHT) {
        int c = portCol_, d = mask == EPBM_RIGHT ? 1 : -1;
        for (;;) {   // la siguiente casilla que aplica
            c += d;
            if (c < 0 || c > 2) break;
            if (portBit(r.out, c)) { portCol_ = c; return; }
        }
        if (mask == EPBM_LEFT) portsOpen_ = false;   // (de la primera, sale)
        return;
    }
    else if (mask == EPBM_A) {
        int bit = portBit(r.out, portCol_);
        if (!bit) return;
        MidiKeys::SetPortFlags(r.name, r.flags ^ bit);
        MidiKeys::SavePorts();
        return;
    }
    if (portRow_ < n && !portBit(rows[portRow_].out, portCol_)) portCol_ = 0;   // (en el renglón nuevo, una que aplique)
}

void ProjectView::drawPorts() {
    GUIColor bg = ColorOf(CD_BACKGROUND), fg = ColorOf(CD_NORMAL);
    GUIColor acc = ColorOf(CD_HILITE2);
    GUIColor card = Mix(bg, fg, GridPct(8)), rule = Mix(bg, fg, GridPct(20));
    GUIColor dim = Mix(bg, fg, 50), faint = Mix(bg, fg, 28);
    GUIColor green(29, 219, 109);
    const int X = 12, W = 616;
    const int CX[3] = {404, 484, 564};   // el centro de PISTA, SYNC y MAPEO
    static const char *cname[3] = {"PISTA", "SYNC", "MAPEO"};
    DrawText(X + 8, 44, "PUERTOS MIDI", dim, 1);
    std::vector<PortRow> rows;
    portRows(rows);
    if (rows.empty()) {
        DrawText(X + 16, 90, "conecta un aparato MIDI:", dim, 1);
        DrawText(X + 16, 114, "aparece aquí solo", dim, 1);
    }
    for (int c = 0; c < 3; c++) DrawText(CX[c] - 8 * TextLen(cname[c]), 44, cname[c], dim, 1);
    // de 11 en 11 renglones (con encabezados de entradas y salidas)
    const int PER = 11;
    int first = portRow_ >= PER ? portRow_ - PER + 1 : 0;
    int y = 66;
    bool lastOut = false, any = false;
    for (int i = first; i < (int)rows.size() && i < first + PER; i++) {
        const PortRow &r = rows[i];
        if (!any || r.out != lastOut) {   // ENTRAN / SALEN
            DrawText(X + 8, y + 4, r.out ? "SALEN" : "ENTRAN", faint, 1);
            y += 24;
            any = true;
            lastOut = r.out;
        }
        bool here = i == portRow_;
        if (here) FillRect(X, y, W, 28, card, 6);
        FillRect(X + 12, y + 10, 8, 8, r.now ? green : faint, 4);   // conectado o no
        std::string nm = r.name;
        if (nm.size() > 18) nm = nm.substr(0, 18);
        DrawText(X + 28, y + 6, nm.c_str(), r.now ? fg : dim, 1);
        if (r.bt) DrawText(X + 28 + 16 * TextLen(nm.c_str()) + 8, y + 6, "BT", faint, 1);
        for (int c = 0; c < 3; c++) {
            int bit = portBit(r.out, c);
            int cx = CX[c];
            if (here && c == portCol_ && bit) FrameRect(cx - 14, y + 1, 28, 26, acc, 4, 2);
            if (!bit) DrawText(cx - 8, y + 6, "-", faint, 1);
            else if (r.flags & bit) FillRect(cx - 7, y + 7, 14, 14, acc, 7);
            else FillRect(cx - 3, y + 11, 6, 6, faint, 3);
        }
        y += 30;
    }
    {   // + Buscar por Bluetooth (el último renglón)
        bool here = portRow_ == (int)rows.size();
        y += 6;
        if (y > 400) y = 400;
        if (here) FillRect(X, y, W, 28, card, 6);
        if (here) FrameRect(X, y, W, 28, acc, 6, 2);
        DrawText(X + 14, y + 6, "+ Buscar por Bluetooth", acc, 1);
    }
    FillRect(12, 432, 616, 2, rule);
    DrawText(16, 446, portRow_ == (int)rows.size() ? "A busca aparatos nuevos  B sale" : "A prende/apaga  B+A olvida  B sale", dim, 1);
}

// trk2als: buscar por Bluetooth: lo que encuentra (solo aparatos MIDI);
// A da de alta el elegido, B regresa a la lista
void ProjectView::btInput(unsigned short mask) {
    std::vector<MidiKeys::BtDev> l;
    int secs = 0;
    std::string msg;
    MidiKeys::BtStatus(l, secs, msg);
    int n = (int)l.size();
    if (mask == EPBM_B || mask == EPBM_LEFT) { btOpen_ = false; return; }
    if (!n) { if (mask == EPBM_A) MidiKeys::BtSearch(); return; }   // (ya terminó sin nada: A busca otra vez)
    if (btRow_ >= n) btRow_ = n - 1;
    if (mask == EPBM_UP) btRow_ = (btRow_ + n - 1) % n;
    else if (mask == EPBM_DOWN) btRow_ = (btRow_ + 1) % n;
    else if (mask == EPBM_A) {
        const MidiKeys::BtDev &d = l[btRow_];
        if (d.state == MidiKeys::BT_ADDING) return;
        MidiKeys::BtAdd(d.mac);
    }
}

void ProjectView::drawBt() {
    GUIColor bg = ColorOf(CD_BACKGROUND), fg = ColorOf(CD_NORMAL);
    GUIColor acc = ColorOf(CD_HILITE2);
    GUIColor card = Mix(bg, fg, GridPct(8)), rule = Mix(bg, fg, GridPct(20));
    GUIColor dim = Mix(bg, fg, 50);
    GUIColor green(29, 219, 109), red(255, 90, 90);
    const int X = 12, W = 616;
    std::vector<MidiKeys::BtDev> l;
    int secs = 0;
    std::string msg;
    bool busy = MidiKeys::BtStatus(l, secs, msg);
    DrawText(X + 8, 44, "BUSCAR POR BLUETOOTH", dim, 1);
    char b[64];
    if (!msg.empty()) snprintf(b, sizeof(b), "%s", msg.c_str());
    else if (secs > 0) snprintf(b, sizeof(b), "Buscando... %d s", secs);
    else if (busy) snprintf(b, sizeof(b), "Dando de alta...");
    else snprintf(b, sizeof(b), l.empty() ? "No encontré aparatos MIDI" : "Listo");
    DrawText(X + 8, 72, b, acc, 1);
    if (l.empty() && !busy) DrawText(X + 8, 110, "Prende el aparato en modo Bluetooth", dim, 1);
    if (l.empty() && !busy) DrawText(X + 8, 134, "y A busca otra vez", dim, 1);
    for (int i = 0; i < (int)l.size() && i < 9; i++) {
        int y = 104 + i * 34;
        bool here = i == btRow_;
        if (here) { FillRect(X, y, W, 30, card, 6); FrameRect(X, y, W, 30, acc, 6, 2); }
        std::string nm = l[i].name;
        if (nm.size() > 22) nm = nm.substr(0, 22);
        DrawText(X + 14, y + 7, nm.c_str(), fg, 1);
        static const char *st[5] = {"nuevo", "ya está", "conectando...", "listo", "no se pudo"};
        int s = l[i].state < 0 || l[i].state > 4 ? 0 : l[i].state;
        GUIColor sc = s == MidiKeys::BT_DONE || s == MidiKeys::BT_KNOWN ? green : s == MidiKeys::BT_FAILED ? red : acc;
        DrawText(X + W - 12 - 16 * TextLen(st[s]), y + 7, st[s], sc, 1);
    }
    FillRect(12, 432, 616, 2, rule);
    DrawText(16, 446, "A da de alta   B regresa", dim, 1);
}

void ProjectView::CtlFlash(int action) {
    ctlFlash_ = action;
    ctlFlashAt_ = SDL_GetTicks();
    if (action >= 0 && action < MidiMap::COUNT) ctlRow_ = MidiMap::RowOf(action);
    isDirty_ = true;
}

void ProjectView::drawCtl() {
    GUIColor bg = ColorOf(CD_BACKGROUND), fg = ColorOf(CD_NORMAL);
    GUIColor acc = ColorOf(CD_HILITE2);
    GUIColor card = Mix(bg, fg, GridPct(8)), rule = Mix(bg, fg, GridPct(20));
    GUIColor dim = Mix(bg, fg, 50);
    DrawText(20, 44, "MIDI MAP", dim, 1);
    int learn = MidiMap::Learning();
    bool blink = (SDL_GetTicks() / 250) % 2 == 0;
    // trk2als: dos columnas, como en el mockup: botones | perillas
    const int B = MidiMap::BUTTONS, CW = 302;
    for (int c = 0; c < 2; c++) {
        int X = 12 + c * (CW + 12);
        DrawText(X + 8, 70, c ? "PERILLAS" : "BOTONES", dim, 1);
        for (int r = 0; r < B; r++) {
            int a = MidiMap::Order(c * B + r);
            int y = 94 + r * 40;
            bool here = c * B + r == ctlRow_;
            if (here) { FillRect(X, y, CW, 36, card, 6); FrameRect(X, y, CW, 36, acc, 6, 2); }
            if (a == ctlFlash_) FillRect(X + 4, y + 9, 6, 18, acc, 2);   // lo que acabas de tocar
            DrawText(X + 14, y + 10, MidiMap::Name(a), fg, 1);
            std::string v;
            GUIColor vc = fg;
            if (a == learn) { v = "toca"; vc = blink ? acc : dim; }
            else {
                v = MidiMap::Describe(a);
                if (v.empty()) { v = "-"; vc = dim; }
            }
            DrawText(X + CW - 10 - 16 * TextLen(v.c_str()), y + 10, v.c_str(), vc, 1);
        }
    }
    FillRect(12, 432, 616, 2, rule);
    DrawText(16, 446, learn >= 0 ? "toca el control  B cancela" : "A aprende  B+A borra  B sale", dim, 1);
}

void ProjectView::drawMenu() {
    if (ctlOpen_) { drawCtl(); return; }
    if (portsOpen_) { if (btOpen_) drawBt(); else drawPorts(); return; }
    GUIColor bg = ColorOf(CD_BACKGROUND), fg = ColorOf(CD_NORMAL);
    GUIColor acc = ColorOf(CD_HILITE2);
    GUIColor card = Mix(bg, fg, GridPct(8)), rule = Mix(bg, fg, GridPct(20));
    GUIColor dim = Mix(bg, fg, 50);
    // las secciones, con una raya después de Canción y antes de Proyecto
    const int LX = 12, LW = 222, LY = 40;
    FillRect(LX, LY, LW, 382, card, 8);
    int y = 48;
    for (int s = 0; s < MSECS; s++) {
        if (s == 1 || s == MSECS - 1) { FillRect(LX + 12, y + 3, LW - 24, 2, rule); y += 10; }
        bool here = s == mSec_i_;
        if (here) FillRect(LX + 6, y, LW - 12, 30, mCol_ == 0 ? acc : Mix(bg, fg, GridPct(20)), 5);
        DrawText(LX + 14, y + 7, mSec_[s], here && mCol_ == 0 ? bg : fg, 1);
        y += 33;
    }
    // los ajustes de la sección
    const int RX = 244, RW = 384;
    int s = mSec_i_;
    std::string title = mSec_[s];
    if (s == 7) title = "Grabar, warp y lanzar";
    title = ToLatin1(title);   // en mayúsculas, con todo y tildes
    for (size_t k = 0; k < title.size(); k++) {
        unsigned char c = (unsigned char)title[k];
        if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7)) title[k] = (char)(c - 32);
    }
    DrawText(RX + 8, 44, FromLatin1(title).c_str(), dim, 1);
    for (int i = 0; i < mCount_[s]; i++) {
        const MItem &it = mItem_[s][i];
        int iy = 72 + i * 44;
        bool here = mCol_ == 1 && i == mItem_i_[s];
        if (here) {
            FillRect(RX, iy, RW, 38, card, 6);
            FrameRect(RX, iy, RW, 38, acc, 6, 2);
        }
        bool act = it.kind == MK_ACTION;
        DrawText(RX + 12, iy + 11, it.label, act ? fg : dim, 1);
        if (act) {
            if (here) {   // el botoncito de hacer
                int cx = RX + RW - 36, cy = iy + 5;
                FillRect(cx, cy, 28, 28, acc, 14);
                for (int k = 0; k < 9; k++) {
                    int hh = (9 - k) * 2 - 1;
                    FillRect(cx + 11 + k, cy + 14 - hh / 2, 1, hh, bg);
                }
            }
            continue;
        }
        std::string val = menuValue(it);
        int room = (RW - 24 - 16 * TextLen(it.label) - 16) / 16;
        if (room < 1) room = 1;
        std::string lv = ToLatin1(val);
        if ((int)lv.size() > room) lv = lv.substr(0, room);
        int vx = RX + RW - 12 - 16 * (int)lv.size();
        if (here) FillRect(vx - 5, iy + 6, 16 * (int)lv.size() + 10, 26, acc, 4);
        DrawText(vx, iy + 11, FromLatin1(lv).c_str(), here ? bg : fg, 1);
        if (it.kind == MK_AUDIOIN && AudioIO::InputOn()) {   // trk2als: el medidor de la entrada
            float shown = AudioIO::MeterLevel();
            int mw = RW - 24, mx = RX + 12, my = iy + 33;
            FillRect(mx, my, mw, 4, Mix(bg, fg, GridPct(20)));
            int w = (int)(mw * shown);
            if (w > mw) w = mw;
            int gw = w < mw * 85 / 100 ? w : mw * 85 / 100;
            if (gw > 0) FillRect(mx, my, gw, 4, GUIColor(80, 220, 120));
            if (w > gw) FillRect(mx + gw, my, w - gw, 4, shown > 0.98f ? GUIColor(255, 90, 90) : GUIColor(240, 200, 60));
        }
    }
    // la franja de ayuda
    FillRect(12, 432, 616, 2, rule);
    const char *help = mCol_ == 0 ? "^v sección  > entra" :
                       (mItem_[s][mItem_i_[s]].kind == MK_ACTION ? "A hace  < sale" : "A+<> cambia  < sale");
    DrawText(16, 446, help, dim, 1);
}
