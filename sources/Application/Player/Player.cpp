#include "Application/Mixer/InsertFx.h"
#include "Player.h"
#include "MidiOut.h"
#include "Application/Views/UIController.h"
#include "Services/Link/LinkBridge.h"
extern double g_renderedSamples;   // AudioOut.cpp
#include "Services/Audio/Audio.h"
#include "Services/Audio/AudioDriver.h"
#include "Application/Mixer/MixerService.h"
#include "Application/Model/Config.h"
#include <math.h>
#include <stdarg.h>
#include <unistd.h>
#include <fstream>
#include "System/FileSystem/FileSystem.h"
#include "Application/Views/BaseClasses/ViewEvent.h"
#include "System/io/Status.h"
#include "System/System/System.h"
#include "Application/Instruments/CommandList.h"
#include "Application/Instruments/I_Instrument.h"
#include "Application/Utils/char.h"
#include "System/Console/n_assert.h"
#include "Application/Player/TablePlayback.h"
#include "Application/Model/Groove.h"
#include <math.h>
#include <string.h>
#include "Services/Midi/MidiService.h"
#include "Application/Instruments/SampleInstrument.h"

// Private constructor - Singleton

Player::Player() {

    isRunning_ = false;
    for (int ch = 0; ch < SONG_CHANNEL_COUNT; ch++)
        for (int v = 0; v < VOICE_COUNT; v++) { liveNote_[ch][v] = -1; liveAge_[ch][v] = 0; }
    liveClock_ = 0;
    project_ = 0;
    viewData_ = 0;
    linkWait_ = false;   // trk2als: Link
    linkOrigin_ = 0;
    linkInteg_ = 0;
    linkQueue_ = -1;
    linkSlices_ = 0;
    linkLastTempo_ = -1;
    linkStartStop_ = linkSeenPlaying_ = linkRemoteStart_ = linkRemoteStop_ = false;
    linkResync_ = false;
    linkResyncAt_ = 0;
    linkPeersSeen_ = -1;
    barSlice_ = 0;
    sliceRendered_ = 0; sliceBar_ = 0; sliceStep_ = 0;
    metroStep_ = 0;
    sliceCount_ = 0;
    sliceAtMs_ = 0;
    autoRec_ = false;
    autoRecPending_ = false;
    countInRequest_ = false;
    midiClockRunning_ = false;
    midiAnchor_ = 0;
    midiAnchorOk_ = false;
    liveCall_ = false;
    memset(liveMidi_, 0, sizeof(liveMidi_));
    for (int ch = 0; ch < SONG_CHANNEL_COUNT; ch++) {
        for (int v = 0; v < VOICE_COUNT; v++) { midiOn_[ch][v] = -1; midiOnCh_[ch][v] = 0; }
        midiLastNote_[ch] = -1; midiLastVel_[ch] = 0; midiSerial_[ch] = 0;
    }
    countInRec_ = true;
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        launched_[i] = -1; stopCell_[i] = -1; editWinClip_[i] = -1;
        editPend_[i] = false; editPendClip_[i] = -1; editPhase_[i] = 0;
    }
    sceneRow_ = scenePending_ = -1; sceneStart_ = 0;
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) { clipFolRow_[i] = clipFolPend_[i] = -1; clipFolStart_[i] = 0; }
    followHold_ = false;
    countIn_ = false;
    countStep_ = 0;
    countFirst_ = false;
    viewData_=0;
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {   // trk2als
        autoInstr_[i] = 0;
        previewInstr_[i] = 0;
        autoLastPos_[i] = -1;
        autoStep_[i] = 0;
        autoStepSlice_[i] = 0;
    }
	mixer_=new PlayerMixer();

    lastSongPos_ = 0;
    mode_=PM_SONG;
	sequencerMode_=SM_SONG;   // trk2als: arranca en Song; el modo Live (escenas que dan vueltas, como el Move) con B + izq/der
	lastPercentage_=0;
	retrigAllImmediate_=false;
	startTime_=0;
	currentTime_=0;

	for (int i=0;i<SONG_CHANNEL_COUNT;i++) {
		instrumentOnChannel_[i][0] = ' ';
		instrumentOnChannel_[i][1] = ' ';
		instrumentOnChannel_[i][2] = '\0';
    }
}

Player *Player::GetInstance() {
	if (instance_==0) {
        instance_ = new Player();
    }
    return instance_;
}

bool Player::Init(Project *project,ViewData *viewData) {

    viewData_ = viewData;
    project_ = project;

    if (!mixer_->Init(project)) {
        return false;
    }

    mixer_->AddObserver((*this));
    SyncMaster *sync = SyncMaster::GetInstance();
    sync->SetTempo(project_->GetTempo());
	return mixer_->Start();
}

void Player::Reset() {
    // trk2als: nada de lo que apunta al proyecto que se cierra sobrevive
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        timed_[i].clear();
        autoApplied_[i].clear();
        autoInstr_[i] = 0;
    }
    autoRec_ = autoRecPending_ = countIn_ = false;
    viewData_ = 0;
    project_ = 0;
    mixer_->RemoveObserver(*this);
	Close();
}

void Player::Close() {
    mixer_->Stop();
    mixer_->Close();
}

void Player::SetChannelMute(int channel,bool mute) {
    mixer_->SetChannelMute(channel, mute);
}

bool Player::IsChannelMuted(int channel) {
    return mixer_->IsChannelMuted(channel);
}

void Player::Start(PlayMode mode, bool forceSongMode) {

    mixer_->Lock();

    lastBeatCount_ = 0;

    // Get start time for clock

    System *system = System::GetInstance();
    now_ = startClock_ = system->GetClock();

    // Sets play mode.
    // DO I need playMode_ in view data ?
    // Seems like duplicate with mode_

    viewData_->playMode_ = (forceSongMode ? PM_SONG : mode);

    // Always set position, allows for playing song with chain offset
    unsigned playPos = viewData_->songY_ + viewData_->songOffset_;
    lastSongPos_ = playPos;

    // Clear all channel based data

    mixer_->ResetMap();   // trk2als: arrancando, cada pista en su canal
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        mixer_->StopChannel(i);
        timeToLive_[i] = 0;
        timeToStart_[i]=0;
        timed_[i].clear();
        for (int v = 0; v < 4; v++) voiceEnd_[i][v] = 0;
        autoStep_[i] = 0;
        autoStepSlice_[i] = sliceCount_;
        audioStarted_[i] = false;
        SampleInstrument::SetChannelSync(mixer_->Phys(i), isAudio(i));
		TablePlayback &tpb=TablePlayback::GetTablePlayback(i);
		tpb.Stop();
    }

    // Tell the instruments we're starting

    project_->GetInstrumentBank()->OnStart();

    Groove::GetInstance()->Reset();

    // Let's get started !

    SyncMaster::GetInstance()->Start();
    linkStart();   // trk2als: con Link, esperar al siguiente compás de la sesión

    firstPlayCycle_ = true;
    mode_ = viewData_->playMode_;
    // trk2als: precuenta (grabar automatización sin nada sonando)
    countIn_ = countInRequest_;
    countInRequest_ = false;
    countStep_ = 0;
    countFirst_ = true;

    mixer_->OnPlayerStart();

    MidiService *ms = MidiService::GetInstance();
    ms->OnPlayerStart();

    switch (viewData_->playMode_) {
    case PM_SONG: {
        for (int i = 0; i < 8; i++) {
            mixer_->StartChannel(i);
            updateSongPos(playPos, i, viewData_->chainRow_);
        }
    } break;

    case PM_LIVE: {
        for (int i = 0; i < 8; i++) {
            if ((liveQueueingMode_[i] == QM_CHAINSTART) ||
                (liveQueueingMode_[i] == QM_PHRASESTART) ||
                (liveQueueingMode_[i] == QM_TICKSTART)) {
                mixer_->StartChannel(i);
                updateSongPos(liveQueuePosition_[i], i,
                              liveQueueChainPosition_[i]);
                liveQueueingMode_[i] = QM_NONE;
            }
        }
    } break;

    case PM_CHAIN:
    case PM_PHRASE: {
        int currentChannel = viewData_->songX_;
        mixer_->StartChannel(currentChannel);
        ;
        int currentChainPos = viewData_->chainRow_;
        if (isAudio(currentChannel)) currentChainPos = 0; // trk2als: el loop desde el principio
        updateSongPos(playPos, currentChannel, currentChainPos);
    } break;
    case PM_AUDITION: {
	    int currentChannel = viewData_->songX_;
	    mixer_->StartChannel(currentChannel);
	    int currentChainPos = viewData_->chainRow_;
	    int currentPhrasePos = viewData_->phraseCurPos_;
	    // uses hop for PhrasePos
	    updateSongPos(playPos, currentChannel, currentChainPos, currentPhrasePos);
	} break;
		default:
            NInvalid;
            break;
        }

        startTime_ = mixer_->GetAudioOut()->GetStreamTime();

        SetChanged();
        PlayerEvent pe(PET_START);
        NotifyObservers(&pe);

        isRunning_ = true; // keep last !!!!
        mixer_->Unlock();
}

void Player::Stop() {

    mixer_->Lock();

    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        mixer_->ChokeChannel(i);   // trk2als: que no siga sonando el one-shot
        mixer_->StopChannel(i);
        timed_[i].clear();
        clearAutomation(i);   // trk2als: el instrumento vuelve a su valor
    }
    MidiService::GetInstance()->OnPlayerStop();
    mixer_->OnPlayerStop();
    autoRec_ = false;   // trk2als: parar también deja de grabar
    sceneRow_ = scenePending_ = -1;   // trk2als: se acaba la secuencia de escenas
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) clipFolRow_[i] = clipFolPend_[i] = -1;
    autoRecPending_ = false;
    countIn_ = false;

    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) midiAllOff(i, false);   // trk2als: MIDI externo: nada pegado
    midiAnchorOk_ = false;
    if (midiClockRunning_) {   // trk2als: reloj MIDI: Stop (cuando se oye el final)
        static const unsigned char fc = 0xFC;
        MidiOut::Send(&fc, 1, midiLatency(), MidiOut::TO_ALL);
        midiClockRunning_ = false;
    }
    SyncMaster::GetInstance()->Stop();
    isRunning_ = false;
    linkWait_ = false;
    if (linkStartStop_ && !linkRemoteStop_) LinkBridge::SetPlaying(false);
    linkRemoteStop_ = false;
    SetChanged();
	PlayerEvent pe(PET_STOP);
	NotifyObservers(&pe);

	mixer_->Unlock();
}

char *Player::GetPlayedNote(int channel) {
    return mixer_->GetPlayedNote(channel);
}

char *Player::GetPlayedOctive(int channel) {
    return mixer_->GetPlayedOctive(channel);
}

char *Player::GetPlayedInstrument(int channel) {
	if( (mixer_->GetPlayedOctive(channel))[1] == ' ' ){
		return mixer_->GetPlayedOctive(channel);
	} else {
		if (!IsChannelMuted(channel)) {
			return (char *)(&(instrumentOnChannel_[channel][0]));
		} else {
            return "--";
        }
    }
}

char *Player::GetLiveIndicator(int channel) {

    bool blink = true;

    switch (liveQueueingMode_[channel]) {
    case QM_CHAINSTART:
    case QM_CHAINSTOP:
        blink = (now_ - startClock_) % 500 < 250;
        break;
    case QM_PHRASESTART:
    case QM_PHRASESTOP:
        blink = (now_ - startClock_) % 125 < 72;
        break;
    case QM_TICKSTART:
        blink = (now_ - startClock_) % 75 < 37;
        break;
    case QM_NONE:
        break;
    }
    if (blink) {
		switch (liveQueueingMode_[channel]) {
        case QM_CHAINSTART:
        case QM_PHRASESTART:
        case QM_TICKSTART:
            if (!IsChannelMuted(channel)) {
                return (">");
            } else {
                return ("-");
            }
            break;
        case QM_CHAINSTOP:
        case QM_PHRASESTOP:
            return "_";
            break;
        case QM_NONE:
            break;
        }
    }
    return " ";
}

void Player::SetSequencerMode(SequencerMode mode) {
    if (isRunning_) {
        switch (mode) {
        case SM_LIVE:
            mode_ = PM_LIVE;
            break;
        case SM_SONG:
            mode_ = PM_SONG;
            break;
        }
    }
    sequencerMode_ = mode;
}

SequencerMode Player::GetSequencerMode() { return sequencerMode_; }

bool Player::IsChannelPlaying(int channel) {
    return mixer_->IsChannelPlaying(channel);
}

// Handles start button on any screen BUT the song screen

void Player::OnStartButton(PlayMode origin,unsigned int from,bool startFromPrevious,unsigned char chainPos) {

	switch(GetSequencerMode()) {

        case SM_SONG:

			// If sequencer not running, start otherwise stop

			if (isRunning_ && viewData_->playMode_ != PM_AUDITION) {
                Stop();
            } else {
				for (int i=0;i<SONG_CHANNEL_COUNT;i++) {
                    liveQueueingMode_[i] = QM_NONE;
                }
				Start(origin,startFromPrevious);
            }
            break;
		case SM_LIVE: // doesn't make much sense here
            break;
        }
}

// Handles start on song screen
void Player::OnSongStartButton(unsigned int from,unsigned int to,bool requestStop,bool forceImmediate) {

    switch(GetSequencerMode()) {

        case SM_SONG:

			// If sequencer not running, start otherwise stop

			if (isRunning_ && viewData_->playMode_ != PM_AUDITION) {
				if (!forceImmediate) {
                    Stop();
                } else {
					// Get current song row and queue for immediate retrigger
                    retrigPos_ = viewData_->songY_ + viewData_->songOffset_;
                    retrigAllImmediate_=true;
				}
            } else {
                for (int i=0;i<SONG_CHANNEL_COUNT;i++) {
        			liveQueueingMode_[i]=QM_NONE;
                }
                Start(PM_SONG,false);
            }
            break;

		case SM_LIVE:

            // Get current song row
            unsigned char songPos=viewData_->songY_+viewData_->songOffset_;

            if (!IsRunning()) {

                // not playing; we queue the chains in the selection
                // that contain something then start the player

                for (unsigned int i = 0; i < SONG_CHANNEL_COUNT; i++) {
                    if ((i<from)||(i>to)) {
						QueueChannel(i,QM_NONE,0);
                    } else {
                        if (isPlayable(songPos,i,0)) {
                            QueueChannel(i, QM_CHAINSTART, songPos, 0);
                        }
                    }
                }

                Start(PM_LIVE, false);

            } else { // Player already running

                // Queue all chain in the given selection

                for (unsigned int i = from; i < to + 1; i++) {

                    QueueingMode mode = QM_NONE;

                    uchar row = songPos;

                    // trk2als: como el live mode de LSDJ: START espera a que
                    // termine el clip que suena; START, START entra al compás.
                    // Select+Start detiene al terminar el clip; Select+Start,
                    // Start, al compás. Una pista callada entra al compás.
                    QueueingMode q = liveQueueingMode_[i];
                    bool playing = mixer_->IsChannelPlaying(i);
                    bool stopQueued = (q == QM_CHAINSTOP || q == QM_PHRASESTOP);
                    if (!requestStop) {
                        if (stopQueued) {
                            mode = QM_PHRASESTOP;
                            row = liveQueuePosition_[i];
                        } else if (findPlayable(&row, i, 0)) {
                            if (forceImmediate) {
                                mode = QM_TICKSTART;
                            } else {
                                bool again = (q == QM_CHAINSTART || q == QM_PHRASESTART) &&
                                             liveQueuePosition_[i] == row;
                                mode = (again || !playing) ? QM_PHRASESTART : QM_CHAINSTART;
                            }
                        }
                    } else if (!playing) { // nada que detener: quita lo que esperaba
                        QueueChannel(i, QM_NONE, row, 0);
                    } else { // modifier = onStop from song screen
                        mode = stopQueued ? QM_PHRASESTOP : QM_CHAINSTOP;
                    }
                    if (mode != QM_NONE) {
                        QueueChannel(i, mode, row, 0);
                    }
                }
            }
            break;
        }
}

bool Player::IsRunning() { return isRunning_; }

bool Player::Clipped() { return mixer_->Clipped(); }

/************************************************************
 trk2als: pistas de audio
 ************************************************************/

#define AUDIO_PHRASE 0xFE // phrase virtual de un canal de audio
#define CLIP_PHRASE 0xFD  // trk2als: compás de un clip MIDI propio (Model/Clip.h)

bool Player::isAudio(int channel) {
    return project_ && project_->IsAudioChannel(channel);
}

int Player::audioBars(uchar clip) {
    if (clip >= MAX_SAMPLEINSTRUMENT_COUNT) return 0;
    I_Instrument *instr = project_->GetInstrumentBank()->GetInstrument(clip);
    if (!instr || instr->GetType() != IT_SAMPLE) return 0;
    // la celda dura lo que el loop (DESDE..HASTA; LARGO es ese largo)
    Variable *v = instr->FindVariable(SIP_LOOPBARS);
    int bars = v ? v->GetInt() : 1;
    return (bars < 1) ? 1 : ((bars > 16) ? 16 : bars);
}

// Contenido de la chain en una posición; en canales de audio, una chain virtual
uchar Player::chainStep(int channel, uchar chain, int pos) {
    if (chain == 0xFF || pos < 0 || pos > 15) return 0xFF;
    if (isAudio(channel)) {
        return (pos < audioBars(chain)) ? AUDIO_PHRASE : 0xFF;
    }
    // trk2als: las pistas MIDI tocan sus clips propios; cada fila de la
    // "chain" es un compás del clip
    return (pos < viewData_->song_->clips_->Get(chain).pages) ? CLIP_PHRASE : 0xFF;
}

// Arranca el loop al entrar a la celda (o al empezar a tocar a media celda,
// con un offset para que quede en fase con el compás)
void Player::playAudioCell(int channel) {
    uchar clip = viewData_->currentPlayChain_[channel];
    if (clip == 0xFF || viewData_->currentPlayPhrase_[channel] == 0xFF) return;
    int cpos = viewData_->chainPlayPos_[channel];
    int pos = viewData_->phrasePlayPos_[channel];
    {   // trk2als: las curvas del loop van en pasos del archivo
        I_Instrument *ai = project_->GetInstrumentBank()->GetInstrument(clip);
        int st = cpos * 16 + pos;
        if (ai && ai->GetType() == IT_SAMPLE) {
            SampleInstrument *asi = (SampleInstrument *)ai;
            int lb = asi->LoopBarsNow();
            if (lb < 1) lb = 1;
            st = (asi->LoopFromBar() - 1) * 16 + st % (lb * 16);
        }
        autoStep_[channel] = st;
        autoStepSlice_[channel] = sliceCount_;
    }
    bool atStart = (cpos == 0 && pos == 0);
    if (audioStarted_[channel] && !atStart) return;

    int bars = audioBars(clip);
    if (bars == 0) return;
    I_Instrument *instrument =
        project_->GetInstrumentBank()->GetInstrument(clip);
    {   // trk2als: desactivado: corre pero no suena
        Variable *off = instrument ? instrument->FindVariable(SIP_CLIPOFF) : 0;
        if (off && off->GetInt()) { mixer_->StopInstrument(channel); audioStarted_[channel] = true; return; }
    }
    Variable *root = instrument->FindVariable(SIP_ROOTNOTE);
    int note = root ? root->GetInt() : 60;

    mixer_->StopInstrument(channel);
    SampleInstrument::SetChannelSync(mixer_->Phys(channel), true);
    mixer_->StartInstrument(channel, instrument, note, true);
    if (!atStart) {
        // posición dentro del loop (la celda puede durar varias vueltas)
        int loopBars = (instrument->GetType() == IT_SAMPLE) ? ((SampleInstrument *)instrument)->LoopBarsNow() : bars;   // (el candado: 1)
        if (loopBars < 1) loopBars = 1;
        int step = (cpos * 16 + pos) % (loopBars * 16);
        int offset = (step * 256) / (loopBars * 16);
        if (offset > 0xFF) offset = 0xFF;
        instrument->ProcessCommand(mixer_->Phys(channel), I_CMD_PLOF, (ushort)(offset << 8));
    }
    instrumentOnChannel_[channel][0] = '0' + (clip / 16 > 9 ? 7 : 0) + clip / 16;
    instrumentOnChannel_[channel][1] = '0' + (clip % 16 > 9 ? 7 : 0) + clip % 16;
    instrumentOnChannel_[channel][2] = '\0';
    audioStarted_[channel] = true;
}

bool Player::isPlayable(int row, int col, int chainPos) {

    uchar *chain = viewData_->song_->data_ + 8 * row + col;
    if (*chain != 0xFF) {
        uchar data = chainStep(col, *chain, chainPos);
    	return (data!=0xFF);
    }
    return false;
}

bool Player::findPlayable(uchar *row, int col, uchar chainPos) {

    // first look if current is fine

    uchar *chain = viewData_->song_->data_ + 8 * (*row) + col;
    if (*chain != 0xFF) {
        uchar data = chainStep(col, *chain, chainPos);
        return (data != 0xFF);
    }

    // Find upwards the first non blank

    while (*row != 255) {
        chain = viewData_->song_->data_ + 8 * (*row) + col;
        if (*chain!=0xFF) {
			break;
		}
        *row -= 1;
    }

    if (*row == 255)
        return false;

    // Find upwards the first blank

    while (*row != 255) {
        chain=viewData_->song_->data_+8*(*row)+col;
        if (*chain == 0xFF) {
            break;
        }
        *row -= 1;
    }

    if (*row == 255) {
        *row = 0;
    } else {
        *row += 1;
    }
    chain = viewData_->song_->data_ + 8 * (*row) + col;
    uchar data=0xFF;
    if (*chain != 0xFF) {
        data = chainStep(col, *chain, chainPos);
    }
    return (data!=0xFF);
}

QueueingMode Player::GetQueueingMode(int i) { return liveQueueingMode_[i]; }

unsigned char Player::GetQueuePosition(int i) { return liveQueuePosition_[i]; }

unsigned char Player::GetQueueChainPosition(int i) {
    return liveQueueChainPosition_[i];
}

// trk2als: TRK_LIVELOG=1 (pruebas): cuándo entra / sale cada pista en live
static void liveLog(const char *what, int ch, int row) {
    static int on = -1;
    if (on < 0) on = getenv("TRK_LIVELOG") ? 1 : 0;
    if (on) fprintf(stderr, "[LIVE] %u %s ch%d row%d\n", SDL_GetTicks(), what, ch, row);
}

void Player::QueueChannel(int i,QueueingMode mode,unsigned char position,unsigned char chainpos) {
    static const char *qn[] = {"queue-none", "queue-clip", "queue-bar", "stop-clip", "stop-bar", "queue-tick"};
    liveLog(qn[mode], i, position);
    liveQueueingMode_[i] = mode;
    liveQueuePosition_[i] = position;
    liveQueueChainPosition_[i] = chainpos;
}

/************************************************************
 Update:
    this one gets called when the audio driver has just sent
    a block of audio and we get room to prepare the next one
 ************************************************************/

void Player::Update(Observable &o,I_ObservableData *d) {

    // Make sure sync's ok

    MidiService::GetInstance()->Trigger();
    project_->Trigger();

	// trk2als: TRK_STALL=1 (pruebas): se traba 60 ms cada 300 rebanadas
	{
        static int stall = -1, n = 0;
        if (stall < 0) stall = getenv("TRK_STALL") ? 1 : 0;
        if (stall && ++n % 300 == 0) usleep(60000);
    }

	// trk2als: Link: el filtro de tiempo se alimenta siempre (al arrancar ya
	// sabe a qué hora sale cada muestra)
	if (!isRunning_ && LinkBridge::Enabled()) {
        double b, t;
        bool p;
        LinkBridge::AudioState(g_renderedSamples, linkLatency(), b, t, p);
    }

	if (isRunning_) {
        SyncMaster *sync = SyncMaster::GetInstance();
        sync->SetTempo(project_->GetTempo());

        // trk2als: Ableton Link: esperar el compás y seguir la fase de la sesión
        if (!linkSlice(sync)) {
            PlayerEvent pe(PET_UPDATE, 0);
            SetChanged();
            NotifyObservers(&pe);
            return;
        }

        // trk2als: precuenta: 4 tiempos de metrónomo y en el uno arranca
        if (countIn_) {
            if (!countFirst_) sync->NextSlice();
            bool beat = countFirst_ || sync->MajorSlice();
            countFirst_ = false;
            if (beat && countStep_ < 16) {
                if (countStep_ % 4 == 0) mixer_->MetronomeClick(countStep_ == 0);
                countStep_++;
                beat = false;
            }
            if (!(beat && countStep_ >= 16)) {
                PlayerEvent pe(PET_UPDATE, 0);
                SetChanged();
                NotifyObservers(&pe);
                return;
            }
            countIn_ = false;   // este es el uno: arranca (grabando, si era para eso)
            if (countInRec_) autoRec_ = true;
        }

        // trk2als: reloj MIDI hacia afuera: cada rebanada es 1/24 de negra (lo
        // que pide el reloj MIDI); sale cuando se oye (el retraso del audio).
        // En el primer pulso, Start
        midiAnchorTick();   // (también para las notas del MIDI externo)
        if (MidiOut::ClockOn()) {
            static const unsigned char fa = 0xFA, f8 = 0xF8;
            if (firstPlayCycle_) MidiOut::SendAt(&fa, 1, midiAt(0), MidiOut::TO_ALL);
            MidiOut::SendAt(&f8, 1, midiAt(0), MidiOut::TO_ALL);
            midiClockRunning_ = true;
        }

        if (!firstPlayCycle_) {
            Groove::GetInstance()->Trigger();
            sync->NextSlice();
            barSlice_ = (barSlice_ + 1) % 96;   // trk2als: dónde vamos en el compás
            if (sync->MajorSlice()) metroStep_++;   // trk2als: otro paso (1/16)
            if (sync->MajorSlice() && metroStep_ % 16 == 0 && mode_ == PM_LIVE) sceneTick();
            // trk2als: el último pedazo antes del uno: los clips que van a
            // cambiar ahí se apagan terminando justo en el compás
            if (barSlice_ == 95 && mode_ == PM_LIVE) preFadeBar(sync);
            triggerLiveChains_ = false;
            if (retrigAllImmediate_) {
				for (int i=0;i<SONG_CHANNEL_COUNT;i++) {
                    QueueChannel(i, QM_TICKSTART, retrigPos_, 0);
                }
                retrigAllImmediate_=false;
			}
			// Don't advance in audition mode
            if (viewData_->playMode_ != PM_AUDITION)
                moveToNextStep();
			if (triggerLiveChains_) {
                triggerLiveChains();
            }
        }

        for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
            if (timeToStart_[i] > 0) {
                if (--timeToStart_[i] == 0) {
                    playCursorPosition(i);
                }
            }
        }
        fireTimed();   // trk2als: los golpes con nudge o subdivisiones
        midiHousekeep();   // trk2als: MIDI externo: lo que ya no debe sonar
        sliceAtMs_ = System::GetInstance()->GetClock();
        updateAutomation();   // trk2als: las lanes de los clips
        sliceCount_++;
        SampleInstrument::sliceClock_ = sliceCount_;

        // trk2als: metrónomo, un click en cada tiempo (4 pasos)
        if (firstPlayCycle_) { metroStep_ = 0; barSlice_ = 0; if (mode_ == PM_LIVE) sceneTick(); }
        sliceBar_ = barSlice_; sliceStep_ = metroStep_;   // (NextBeat: dónde empieza esta rebanada)
        sliceRendered_ = g_renderedSamples;
        if ((firstPlayCycle_ || sync->MajorSlice()) && metroStep_ % 4 == 0 &&
            (project_->FindVariable(VAR_METRONOME)->GetInt() || autoRec_ || autoRecPending_)) {
            mixer_->MetronomeClick(metroStep_ % 16 == 0);
        }
        // trk2als: armado sonando: la grabación empieza en el uno del compás
        if (autoRecPending_ && (firstPlayCycle_ || sync->MajorSlice()) && metroStep_ % 16 == 0) {
            autoRecPending_ = false;
            autoRec_ = true;
        }

        // Initialise retrigger table
        int instrRetrigger[SONG_CHANNEL_COUNT];
        memset(instrRetrigger, -1, SONG_CHANNEL_COUNT * sizeof(int));

        // Process any table commands now

        for (int channel = 0; channel < SONG_CHANNEL_COUNT; channel++) {
            TablePlayback &tpb=TablePlayback::GetTablePlayback(channel);
			if (!tpb.GetAutomation()) {
                TablePlayerChange tpc;
                tpc.timeToLive_=timeToLive_[channel];
                tpc.instrRetrigger_ = -1;
                tpb.ProcessStep(tpc);
				timeToLive_[channel]=tpc.timeToLive_;
                instrRetrigger[channel] = tpc.instrRetrigger_;
            }
        }

        // Do we need to kill a voice ?

        if (sync->TableSlice()) {
            for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
                bool stopped = false;
                if (timeToLive_[i] > 0) {
                    if (--timeToLive_[i] == 0) {
                        mixer_->StopInstrument(i);
                        stopped = true;
                    }
                }
                if (!stopped) {
                    if (instrRetrigger[i] >= 0) {
                        int note = mixer_->GetChannelNote(i);
                        I_Instrument *instr = mixer_->GetInstrument(i);
                        if ((note!=0xFF)&&(instr!=0)) {
                            note += (instrRetrigger[i] > 80)
                                        ? instrRetrigger[i] - 256
                                        : instrRetrigger[i];
                            while (note > 127) {
                                note-=12;
                            }
                            mixer_->StopInstrument(i);
                            mixer_->StartInstrument(i, instr, note, false);
                        }
                    }
                }
            }
        }

        firstPlayCycle_ = false;
        System *system = System::GetInstance();
        now_ = system->GetClock();
    }
    // Always notify refresh to enable VU meter dropoff after pause
    PlayerEvent pe(PET_UPDATE, 0);
    SetChanged();
    NotifyObservers(&pe);
}

bool Player::ProcessChannelCommand(int channel, FourCC cmd, ushort param) {

    I_Instrument *instr = mixer_->GetInstrument(channel);

    switch (cmd) {
    case I_CMD_KILL:
        if (instr) {
            int timeToLive = (param & 0xFF);
            timeToLive_[channel] = timeToLive + 1;
        }
        return true;
    case I_CMD_TMPO:
        if ((param < 400) && (param > 40)) {
            Variable *v = project_->FindVariable(VAR_TEMPO);
            v->SetInt(param);
            SyncMaster *sync = SyncMaster::GetInstance();
            sync->SetTempo(project_->GetTempo());
        }
        return true;
        break;
    case I_CMD_TABL: {
        TableHolder *th = TableHolder::GetInstance();
        TablePlayback &tpb = TablePlayback::GetTablePlayback(channel);
        param = param & 0x7F;
        Table &table = th->GetTable(param);
        tpb.Start(instr, table, false);
        return true;
        break;
    }
    case I_CMD_GROV: {
        Groove *gr = Groove::GetInstance();
        bool all = (param & 0xFF00) != 0;
        param = param & 0xFF;
        if (all) {
            for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
                gr->SetGroove(i, param);
            }
        } else {
            gr->SetGroove(channel, param);
        }
    } break;
    case I_CMD_HOP: {
        bool channel_stop = (param & 0xFF) == 0xFF;
        if (channel_stop) {
            // Stop current channel
            mixer_->StopChannel(channel);

            // If all channels are stopped, stop the song if in song mode.
            if (GetSequencerMode() == SM_SONG) {
                bool all_channels_stopped = true;
                for (int c = 0; c < SONG_CHANNEL_COUNT; c++) {
                    all_channels_stopped &= !mixer_->IsChannelPlaying(c);
                }
                if (all_channels_stopped) {
                    Stop();
                }
            } else {
                liveQueueingMode_[channel] = QM_NONE;
            }
      }
    } break;
        case I_CMD_STOP: {
            switch (GetSequencerMode()) {
            case SM_SONG:
                Stop();
                break;
            case SM_LIVE:
                //            QueueChannel(channel,QM_CHAINSTOP,0);

                mixer_->StopChannel(channel);
                liveQueueingMode_[channel] = QM_NONE;
                break;
            }
        } break;
        default:
			break;
        }
        return false;
}

/********************************************************
 triggerLiveChains:
        look if there's any chain needed to be started
        i.e. they're queued but on a channel that is not
        yet active
 ********************************************************/

void Player::triggerLiveChains() {

    if (mode_ == PM_LIVE) {
        // trk2als: como en Live: lo que entra, en el uno del compás
        if (metroStep_ % 16 != 0) return;
        for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
            if (!(mixer_->IsChannelPlaying(i)) &&
                ((liveQueueingMode_[i] == QM_CHAINSTART) ||
                 (liveQueueingMode_[i] == QM_TICKSTART) ||
                 (liveQueueingMode_[i] == QM_PHRASESTART))) {
                if (findPlayable(&(liveQueuePosition_[i]), i,
                                 liveQueueChainPosition_[i])) {
                    liveLog("start@idle", i, liveQueuePosition_[i]);
                    mixer_->StartChannel(i);
                    updateSongPos(liveQueuePosition_[i], i,
                                  liveQueueChainPosition_[i]);
                }
                liveQueueingMode_[i] = QM_NONE;
            }
        }
    }
}

/********************************************************
 updateSongPos:
    sets current song position for a give channel. the
    last parameter allow to start the song position at a
    give chain position directly (for PM_CHAIN/PM_PHRASE)
 ********************************************************/

// trk2als: el loop del clip (filas de la chain); sin loop, entero
int Player::loopStart(int channel, int chain) {
    int s, e;
    if (chain == 0xFF || isAudio(channel) || !viewData_->song_->GetClipLoop(chain, s, e)) return 0;
    return s;
}

int Player::loopEnd(int channel, int chain) {
    int s, e;
    if (chain == 0xFF || isAudio(channel) || !viewData_->song_->GetClipLoop(chain, s, e)) return 15;
    return e;
}

void Player::updateSongPos(int pos, int channel, int chainPos, int hop) {
    unsigned char *data = viewData_->song_->data_ + channel + 8 * pos;
    viewData_->songPlayPos_[channel]=pos;
	viewData_->currentPlayChain_[channel]=*data;
    if (chainPos == 0) chainPos = loopStart(channel, *data);   // entra al clip por su loop
    audioStarted_[channel] = false;
    updateChainPos(chainPos, channel, hop);
    editPhase_[channel] = viewData_->phrasePlayPos_[channel];   // trk2als: el paso del compás (media página del Launchpad)
}

/********************************************************
 updateChainPos:
	sets current chain position for a give channel
 ********************************************************/

void Player::updateChainPos(int pos, int channel, int hop) {
    unsigned char chain=viewData_->currentPlayChain_[channel];
    if (chain != 0xFF) {
        viewData_->chainPlayPos_[channel]=pos;
		unsigned char step = chainStep(channel, chain, pos);
		unsigned char *data = &step;
		viewData_->currentPlayPhrase_[channel]=*data;
        if (*data == 0xFF) { // This could happen if starting in song mode on a
                             // row where a chain contains no phrase
            mixer_->StopChannel(channel);
        }
    } else {
        viewData_->currentPlayPhrase_[channel] = 0xFF;
        mixer_->StopChannel(channel);
    }
    updatePhrasePos((hop >= 0) ? hop : 0, channel);
}

/********************************************************
 updatePhrasePos:
    sets current phrase position for a give channel.
 ********************************************************/

void Player::updatePhrasePos(int pos, int channel) {

    viewData_->phrasePlayPos_[channel] = pos;

    // See if we need to delay the trigger
    timeToStart_[channel] = 1;

}

void Player::playCursorPosition(int channel) {

    if (isAudio(channel)) {
        playAudioCell(channel);
        return;
    }

    if (viewData_->currentPlayPhrase_[channel] == CLIP_PHRASE) playClipStep(channel);
}

/********************************************************
 moveToNextStep:
    Atomic routine that triggers the next step for all
    playing channels.
 ********************************************************/

// trk2als: estamos en el último pedazo (tick) antes del uno: cada pista que
// cambia de clip o se detiene en el compás apaga su clip de audio en 4 ms
// terminando justo en el uno (la nota que el clip toca ahí ya no alcanza a sonar)
void Player::preFadeBar(SyncMaster *sync) {
    // 25 ms con curva suave (la que mejor sonó; 4 ms se oía como "tic"),
    // sin pasar del tick (a tempos rápidos es más corto que 25 ms)
    int tick = int(sync->GetTickSampleCount());
    int len = tick < 1100 ? tick : 1100;
    int delay = tick - len;
    // la escena que sigue sola (xN): en el uno, sceneTick la va a lanzar; se
    // adelanta aquí la misma cuenta para apagar a tiempo lo que va a cambiar
    bool sceneNext = false;
    if (sceneRow_ >= 0) {
        int rep = viewData_->song_->SceneReps(sceneRow_);
        sceneNext = rep > 0 && followActive() && (metroStep_ + 1 - sceneStart_) / 16 >= rep * sceneBars(sceneRow_);
    }
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        QueueingMode q = liveQueueingMode_[i];
        bool queued = q == QM_PHRASESTART || q == QM_PHRASESTOP || q == QM_CHAINSTART || q == QM_CHAINSTOP;
        if (!queued && !sceneNext && !clipFollowDue(i, 1)) continue;
        if (!mixer_->IsChannelPlaying(i)) continue;
        mixer_->PreFade(i, delay, len);
    }
}

void Player::moveToNextStep() {
    // we'll need to know if any channel is playing

    bool playingChannel = false;

    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        bool liveTriggered = false;

        switch (liveQueueingMode_[i]) {
        case QM_TICKSTART:
            liveQueueingMode_[i] = QM_NONE;
            if (findPlayable(&(liveQueuePosition_[i]), i,
                             liveQueueChainPosition_[i])) {
                liveTriggered = true;
                updateSongPos(liveQueuePosition_[i], i,
                              liveQueueChainPosition_[i]);
            }
            return;
            break;
        case QM_PHRASESTART:
        case QM_PHRASESTOP:
        case QM_CHAINSTART:
        case QM_CHAINSTOP:
        case QM_NONE:
            break;
        }

        Groove *gs = Groove::GetInstance();

        if (mixer_->IsChannelPlaying(i) && !liveTriggered) {
            playingChannel = true;

            if (gs->TriggerChannel(i)) { // If groove says it is time to play
                if (viewData_->currentPlayPhrase_[i] != 0xFF) {
                    int pos = (viewData_->phrasePlayPos_[i]) + 1;
                    // trk2als: editando media página en el Launchpad: da vueltas
                    // ahí, a tempo (el paso del compás manda); entrar y salir
                    // esperan al siguiente compás (si nada espera entrar en la pista)
                    if ((editWinClip_[i] >= 0 || editPend_[i]) && liveQueueingMode_[i] == QM_NONE) {
                        int ph = (editPhase_[i] + 1) % 16;
                        editPhase_[i] = ph;
                        if (ph == 0 && editPend_[i]) {
                            int oldFrom = editWinFrom_[i];
                            bool had = editWinClip_[i] >= 0;
                            editWinClip_[i] = editPendClip_[i];
                            editWinFrom_[i] = editPendFrom_[i];
                            editWinTo_[i] = editPendTo_[i];
                            editPend_[i] = false;
                            if (editWinClip_[i] < 0 && had && viewData_->currentPlayChain_[i] != 0xFF) {
                                updateChainPos(oldFrom / 16, i, 0);   // otra vez todo, desde el compás que se veía
                                continue;
                            }
                        }
                        int wc = editWinClip_[i];
                        if (wc >= 0 && viewData_->currentPlayChain_[i] == wc) {
                            int span = editWinTo_[i] - editWinFrom_[i] + 1;
                            int t = editWinFrom_[i] + (span > 0 ? ph % span : 0);
                            updateChainPos(t / 16, i, t % 16);
                            continue;
                        }
                    }
                    if (pos != 16) {
                        updatePhrasePos(pos, i);
                    } else {   // el siguiente compás del clip
                        if (mode_ != PM_PHRASE || isAudio(i)) {
                            moveToNextPhrase(i);
                        } else {
                            updatePhrasePos(0, i);
                        }
                    }
                }
            }
        }
    }
    // if no channel is playing we allow straight
    // queueing of chains
    if (!playingChannel) {
        triggerLiveChains_ = true;
    }
}

/********************************************************
 moveToNextPhrase:
    Compute what is the next phrase to be triggered on
    the selected channel. Called when the current phrase
    has reached the end
 ********************************************************/

void Player::moveToNextPhrase(int channel, int hop) {

    triggerLiveChains_ = true;   // trk2als: lo lanzado entra al compás (como el Move)

    // First check if we're in live mode and the channel
    // has been trigged in immediate mode. In which case we
    // do the action straight away (START/STOP)

    if (mode_==PM_LIVE) {

        switch (liveQueueingMode_[channel]) {
        case QM_TICKSTART:
        case QM_PHRASESTART:
            if (findPlayable(&(liveQueuePosition_[channel]), channel,
                             liveQueueChainPosition_[channel])) {
                liveLog("start@bar", channel, liveQueuePosition_[channel]);
                updateSongPos(liveQueuePosition_[channel], channel,
                              liveQueueChainPosition_[channel], hop);
            }
            liveQueueingMode_[channel] = QM_NONE;
            return;
            break;
        case QM_PHRASESTOP:
            liveLog("stop@bar", channel, 0);
            mixer_->StopChannel(channel);
            liveQueueingMode_[channel] = QM_NONE;
            return;
        case QM_CHAINSTART:
        case QM_CHAINSTOP:
        case QM_NONE:
            break;
        }
    }

    // If nothing has been triggered, we need to find what is
    // The next phrase to play

    int chain = viewData_->currentPlayChain_[channel];
    int pos = (viewData_->chainPlayPos_[channel]) + 1;

    // Look if there' any data at current position
    // which means we continue in the current chain

    bool canContinue = (pos < 16) && (pos <= loopEnd(channel, chain));
    if (canContinue) {
        canContinue = (chainStep(channel, chain, pos) != 0xFF);
    }

    // If so, we trigger it. Otherwise, we go to the next phrase

    if (canContinue) {
        updateChainPos(pos, channel, hop);
    } else { // Should move to next chain
        // trk2als: como en Live, el clip termina sus notas al acabar (antes la
        // última sonaba hasta la siguiente nota, aunque fuera en otro clip)
        // (menos las que estás tocando en vivo: el teclado sigue sonando
        // aunque el clip dé la vuelta)
        if (!isAudio(channel)) {
            for (int v = 1; v < VOICE_COUNT; v++) if (liveNote_[channel][v] < 0) mixer_->StopVoice(channel, v);
            if (liveNote_[channel][0] < 0) mixer_->StopInstrument(channel);
        }
        if ((mode_==PM_SONG)||(mode_==PM_LIVE)) {
            moveToNextChain(channel, hop); // HOP. here
        } else {
            updateChainPos(loopStart(channel, chain), channel, hop);
        }
    }
}

/********************************************************
 moveToNextChain:
    Compute what is the next chain to be triggered on
    the selected channel. Called when the current chain
    has reached the end.
 ********************************************************/

void Player::moveToNextChain(int channel, int hop) {

    // if there's unplaying channels queue they should be started
    // once all position have been updated

    triggerLiveChains_ = true;

    bool searchNext = true;
    int nextPos=0;
    int chainPosition=0;

    // Hop here ?

    // See if current channel has been queued to play something
    // in normal mode

    if (mode_ == PM_LIVE) {
        switch (liveQueueingMode_[channel]) {

        case QM_CHAINSTART:
        case QM_PHRASESTART:

            if (findPlayable(&(liveQueuePosition_[channel]), channel,
                             liveQueueChainPosition_[channel])) {
                nextPos = liveQueuePosition_[channel];
                liveLog("start@clipend", channel, nextPos);
                searchNext = false;
                liveQueueingMode_[channel] = QM_NONE;
                chainPosition = liveQueueChainPosition_[channel];
            } else {
                liveQueueingMode_[channel] = QM_NONE;
            }
            break;

        case QM_CHAINSTOP:
        case QM_PHRASESTOP:
            liveLog("stop@clipend", channel, 0);
            mixer_->StopChannel(channel);
            liveQueueingMode_[channel] = QM_NONE;
            return;

        case QM_NONE:
            break;
        }
    }

    // if live mode didn't queue anything, we find the next to play

    if (searchNext && mode_ == PM_LIVE) {
        // trk2als: como en el Move / la Session de Live, el clip se repite
        // hasta que lances otra cosa
        nextPos = viewData_->songPlayPos_[channel];
        searchNext = false;
    }
    if (searchNext) {
        int pos = (viewData_->songPlayPos_[channel]) + 1;
        unsigned char *data=viewData_->song_->data_+channel+8*pos;
    	bool loopBack=(*data==0xFF);
        // Check if first step of chain contains somethin, if not we loop back
        if (!loopBack) {
            unsigned char step = chainStep(channel, *data, 0);
            loopBack = (step == 0xFF);
        }
        if (loopBack) {
            data -= 8;
            pos--;
            while (pos >= 0) {
                if (*data == 0xFF) { // we stop searching if there's a blank
                    break;
                } else { // Or if first phrase of chain is empty
                    if (chainStep(channel, *data, 0) == 0xFF) {
                        break;
                    }
                }
                if (pos != 0)
                    data -= 8;
                pos--;
            }
                    pos++;
        }
        nextPos = pos;
    }
    // Do a last check in case we had only one chain and it go destroyed

    if (isPlayable(nextPos, channel, chainPosition)) {
        updateSongPos(nextPos, channel, chainPosition, hop);
    } else {
        mixer_->StopChannel(channel);
    }
}

// trk2als: el plugin de Live dice dónde va la canción (la de Live) mientras
// calcula el sonido de una pista, en el hilo de esa pista
__thread const double *g_hostSongBeats = 0;

double Player::SongBeats() {
    if (g_hostSongBeats) return *g_hostSongBeats;
    double sps = SyncMaster::GetInstance()->GetTickSampleCount();
    if (sps <= 0) return 0;
    double beat = 24.0 * sps;
    if (!isRunning_) return g_renderedSamples / beat;
    double into = (sliceBar_ % 24) * sps + (g_renderedSamples - sliceRendered_);
    return double(sliceStep_ / 4) + into / beat;
}

long Player::NextBeat(double &delaySecs) {
    delaySecs = 0;
    if (!isRunning_) return -1;
    double sps = SyncMaster::GetInstance()->GetTickSampleCount();
    double sr = 44100.0;
    if (sps <= 0) return -1;
    int bar = sliceBar_, step = sliceStep_;
    double into = (bar % 24) * sps + (g_renderedSamples - sliceRendered_);   // muestras dentro del tiempo
    double beat = 24.0 * sps;
    long beats = step / 4;
    while (into >= beat) { into -= beat; beats++; }
    if (into < 0) into = 0;
    delaySecs = (beat - into) / sr;
    return beats + 1;
}

double Player::GetPlayTime() {
    AudioOut *out = mixer_->GetAudioOut();
    double currentTime = out->GetStreamTime();
    if (isRunning_) {
        currentTime_ = currentTime - startTime_;
    }
    return currentTime_;
}

int Player::GetPlayedBufferPercentage() {
    unsigned int beatCount = SyncMaster::GetInstance()->GetBeatCount();
    if (beatCount != lastBeatCount_) {
        lastBeatCount_ = beatCount;
        lastPercentage_ = mixer_->GetPlayedBufferPercentage();
    }
    return lastPercentage_;
}

PlayerEvent::PlayerEvent(PlayerEventType type, unsigned int tickCount)
    : ViewEvent(VET_PLAYER_POSITION_UPDATE) {
    type_ = type;
    tickCount_ = tickCount;
}

PlayerEventType PlayerEvent::GetType() { return type_; }

unsigned int PlayerEvent::GetTickCount() { return tickCount_; }

void Player::StartStreaming(const Path &path) { mixer_->StartStreaming(path); }

void Player::StartStreaming(const Path &path, double speed, double delaySecs,
                            double startFrac, bool loop) {
    mixer_->StartStreaming(path, speed, delaySecs, startFrac, loop);
}
void Player::StopStreaming() { mixer_->StopStreaming(); }
void Player::StartStreamingBeats(WavFile *loaded, std::vector<int> &slices, double speed, double delaySecs, double startFrac) {
    mixer_->StartStreamingBeats(loaded, slices, speed, delaySecs, startFrac);
}

void Player::PreviewNote(int channel, I_Instrument *instr, int note) {
    if (isRunning_ || !instr || channel < 0 || channel >= SONG_CHANNEL_COUNT) return;
    mixer_->Lock();
    mixer_->StartInstrument(channel, instr, (unsigned char)note, true);
    mixer_->Unlock();
}

// trk2als: el teclado MIDI. Un kit: cada golpe suena completo (el kit
// reparte sus voces). Lo demás: la voz que tenga esa nota, una libre o la
// más vieja; al soltar, su release
void Player::LiveNoteOn(int channel, I_Instrument *instr, int note, int vel) {
    if (!instr || !project_ || channel < 0 || channel >= SONG_CHANNEL_COUNT) return;
    note += project_->GetTranspose();
    if (note < 0 || note > 127) return;
    if (vel < 1) vel = 1;
    if (vel > 127) vel = 127;
    bool kit = instr->GetType() == IT_SAMPLE && ((SampleInstrument *)instr)->IsKit();
    int v = 0;
    // trk2als: un Sampler en slice es mono, como en Live: la rebanada nueva le
    // quita la voz a la que sonaba (siempre la voz 0)
    // ... y lo demás usa las voces que diga su caja VOCES (1 = mono)
    int nv = VOICE_COUNT;
    if (!kit && instr->GetType() == IT_SAMPLE) nv = ((SampleInstrument *)instr)->MaxVoices();
    if (nv > VOICE_COUNT) nv = VOICE_COUNT;
    bool slice = (nv <= 1);
    if (!kit) {
        v = slice ? 0 : -1;
        for (int i = 0; i < nv && v < 0; i++) if (liveNote_[channel][i] == note) v = i;
        // (trk2als: primero una voz que el clip no esté usando)
        for (int i = 0; i < nv && v < 0; i++) if (liveNote_[channel][i] < 0 && voiceEnd_[channel][i] <= sliceCount_) v = i;
        for (int i = 0; i < nv && v < 0; i++) if (liveNote_[channel][i] < 0) v = i;
        if (v < 0) {
            v = 0;
            for (int i = 1; i < nv; i++)
                if (liveAge_[channel][i] < liveAge_[channel][v]) v = i;
        }
        liveNote_[channel][v] = note;
        liveAge_[channel][v] = ++liveClock_;
    }
    bool newInstrument = (v == 0) && (mixer_->GetLastInstrument(channel) != instr);
    liveCall_ = true;   // trk2als: (enviar MIDI: sale ya, sin esperar al audio)
    startClipNote(channel, v, instr, (unsigned char)note, vel, newInstrument);
    liveCall_ = false;
}

void Player::LiveNoteOff(int channel, int note) {
    if (!project_ || channel < 0 || channel >= SONG_CHANNEL_COUNT) return;
    note += project_->GetTranspose();
    if (note >= 0 && note < 128 && liveMidi_[channel][note]) {   // trk2als: MIDI externo
        unsigned char off[3] = {(unsigned char)(0x80 | (liveMidi_[channel][note] - 1)), (unsigned char)note, 0};
        MidiOut::Send(off, 3, 0);
        liveMidi_[channel][note] = 0;
    }
    for (int v = 0; v < VOICE_COUNT; v++) {
        if (liveNote_[channel][v] != note) continue;
        liveNote_[channel][v] = -1;
        if (v == 0) mixer_->StopInstrument(channel);
        else mixer_->StopVoice(channel, v);
    }
}

int Player::GetStreamPosition() { return mixer_->GetStreamPosition(); }

void Player::SetStreamEnd(int frame) { mixer_->SetStreamEnd(frame); }

std::string Player::GetAudioAPI() {
    AudioOut *out = mixer_->GetAudioOut();
    return (out)?out->GetAudioAPI():"";
}

std::string Player::GetAudioDevice() {
    AudioOut *out = mixer_->GetAudioOut();
    return (out) ? out->GetAudioDevice() : "";
}

int Player::GetAudioBufferSize() {
    AudioOut *out = mixer_->GetAudioOut();
    return (out) ? out->GetAudioBufferSize() : 0;
}

int Player::GetAudioRequestedBufferSize() {
    AudioOut *out = mixer_->GetAudioOut();
    return (out)?out->GetAudioRequestedBufferSize():0;
}

int Player::GetAudioPreBufferCount() {
    AudioOut *out = mixer_->GetAudioOut();
    return (out) ? out->GetAudioPreBufferCount() : 0;
}

/********************************************************
 trk2als: nudge y subdivisiones
 ********************************************************/

// trk2als: ¿es un kit y esa nota no tiene pad?
static bool kitMiss(I_Instrument *instr, int note) {
    if (!instr || instr->GetType() != IT_SAMPLE) return false;
    SampleInstrument *si = (SampleInstrument *)instr;
    return si->IsKit() && (!si->KitHasPad(note) || si->KitPadMuted(note));   // (o el pad está silenciado)
}

// los golpes programados (nudge y subdivisiones) que ya tocan
void Player::fireTimed() {
    for (int ch = 0; ch < SONG_CHANNEL_COUNT; ch++) {
        std::vector<TimedHit> &q = timed_[ch];
        for (size_t k = 0; k < q.size();) {
            if (q[k].at > sliceCount_) { k++; continue; }
            TimedHit h = q[k];
            q.erase(q.begin() + k);
            if (h.note == 0xFF && midiOn_[ch][h.voice] >= 0)   // trk2als: enviar MIDI: su note off
                midiNoteOff(ch, h.voice, h.delay);
            if (h.note == 0xFF) {   // el final recorrido de una nota con nudge
                if (h.voice == 0) mixer_->StopInstrument(ch);
                else mixer_->StopVoice(ch, h.voice);
                continue;
            }
            if (!h.instr) continue;
            if (midiTrackCh(ch) >= 0)   // trk2als: enviar MIDI
                midiNoteOn(ch, h.voice, midiTrackCh(ch), h.note, h.vel < 0 ? 100 : h.vel, h.delay);
            if (kitMiss(h.instr, h.note)) continue;
            if (h.voice == 0) {
                // trk2als: las subdivisiones del acid se vuelven a tocar (no se deslizan)
                if (h.retrig) SampleInstrument::SetChannelEnded(mixer_->Phys(ch), true);
                mixer_->StopInstrument(ch);
                SampleInstrument::SetChannelSync(mixer_->Phys(ch), false);
                mixer_->StartInstrument(ch, h.instr, h.note, false);
                if (h.vel >= 0) h.instr->ProcessCommand(mixer_->Phys(ch), I_CMD_MVEL, (ushort)(h.vel * 2));
            } else {
                mixer_->StartVoice(ch, h.instr, h.voice, h.note, h.vel);
            }
            if (h.delay > 0) h.instr->SetStartDelay(mixer_->Phys(ch), h.voice, h.delay);
        }
    }
}

/********************************************************
 trk2als: el clip MIDI propio. En cada paso se programan las notas que
 empiezan ahí: el primer golpe después de su nudge (1/24 de paso) y, si está
 subdividida, los demás repartidos en lo que dura; al final, su corte. Cada
 nota toma una de las 4 voces del canal (la libre o la que acaba antes).
 ********************************************************/

bool Player::CapturePos(int channel, double &songStep, int &clip, double &clipStep) {
    clip = -1;
    if (!isRunning_ || channel < 0 || channel >= SONG_CHANNEL_COUNT) return false;
    int tempo = project_->GetTempo();
    if (tempo < 20) tempo = 120;
    double sliceMs = 15000.0 / tempo / 6.0;
    double extra = (double)(System::GetInstance()->GetClock() - sliceAtMs_) / sliceMs;
    if (extra < 0) extra = 0;
    if (extra > 1) extra = 1;
    double frac = ((barSlice_ % 6) + extra) / 6.0;
    songStep = metroStep_ + frac;
    if (viewData_->currentPlayPhrase_[channel] == CLIP_PHRASE && mixer_->IsChannelPlaying(channel) &&
        viewData_->currentPlayChain_[channel] != 0xFF) {
        clip = viewData_->currentPlayChain_[channel];
        clipStep = autoStep_[channel] + frac;
    }
    return true;
}

// trk2als: la Session como en Live
static bool hasClip(ViewData *d, int ch, int row) {
    return row >= 0 && row < 256 && d->song_->data_[ch + SONG_CHANNEL_COUNT * row] != 0xFF;
}

void Player::LaunchClip(int channel, int row) {
    if (!hasClip(viewData_, channel, row)) return;
    SetSequencerMode(SM_LIVE);
    if (!isRunning_) {
        for (int i = 0; i < SONG_CHANNEL_COUNT; i++) if (i != channel) QueueChannel(i, QM_NONE, 0, 0);
        QueueChannel(channel, QM_TICKSTART, row, 0);
        Start(PM_LIVE, false);
        clipFolRow_[channel] = -1;
        clipFolPend_[channel] = row;   // (Start lo borra todo: va después)
        return;
    }
    QueueChannel(channel, QM_PHRASESTART, row, 0);   // en el siguiente compás
    clipFolRow_[channel] = -1;
    clipFolPend_[channel] = row;       // sus vueltas cuentan desde que entra
}

void Player::StopTrack(int channel, int cell) {
    stopCell_[channel] = cell;
    clipFolRow_[channel] = clipFolPend_[channel] = -1;
    if (!isRunning_) { launched_[channel] = -1; return; }
    if (mixer_->IsChannelPlaying(channel)) QueueChannel(channel, QM_PHRASESTOP, viewData_->songPlayPos_[channel], 0);
    else QueueChannel(channel, QM_NONE, 0, 0);
}

// trk2als: borraste el clip que sonaba: se calla ya (sus notas, las
// pendientes y lo que esperaba entrar), no al terminar la vuelta. Las notas
// que estás tocando en vivo siguen
void Player::StopTrackNow(int channel) {
    if (channel < 0 || channel >= SONG_CHANNEL_COUNT) return;
    stopCell_[channel] = -1;
    clipFolRow_[channel] = clipFolPend_[channel] = -1;
    launched_[channel] = -1;
    if (!isRunning_) return;
    MixerService::GetInstance()->Lock();
    liveQueueingMode_[channel] = QM_NONE;
    timed_[channel].clear();
    if (mixer_->IsChannelPlaying(channel)) {
        if (!isAudio(channel)) {
            for (int v = 1; v < VOICE_COUNT; v++) if (liveNote_[channel][v] < 0) mixer_->StopVoice(channel, v);
            if (liveNote_[channel][0] < 0) mixer_->StopInstrument(channel);
        }
        mixer_->StopChannel(channel);
    }
    MixerService::GetInstance()->Unlock();
}

bool Player::PlayingRow(int channel, int row) {
    if (channel < 0 || channel >= SONG_CHANNEL_COUNT || !isRunning_) return false;
    QueueingMode q = liveQueueingMode_[channel];
    if ((q == QM_PHRASESTART || q == QM_CHAINSTART || q == QM_TICKSTART) && liveQueuePosition_[channel] == row) return true;
    return mixer_->IsChannelPlaying(channel) && viewData_->songPlayPos_[channel] == row;
}

void Player::StopAllClips() {
    sceneRow_ = scenePending_ = -1;
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) StopTrack(i);
}

void Player::LaunchScene(int row) {
    SetSequencerMode(SM_LIVE);
    // la escena manda: los clips de sus pistas ya no llevan su propia cuenta
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) clipFolRow_[i] = clipFolPend_[i] = -1;
    if (!isRunning_) {
        bool any = false;
        for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
            bool c = project_->TrackExists(i) && hasClip(viewData_, i, row);
            QueueChannel(i, c ? QM_TICKSTART : QM_NONE, row, 0);
            any |= c;
        }
        if (any) Start(PM_LIVE, false);
        scenePending_ = any ? row : -1;   // (Start lo borra: va después)
        return;
    }
    bool any = false;
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        if (!project_->TrackExists(i)) continue;
        if (hasClip(viewData_, i, row)) { QueueChannel(i, QM_PHRASESTART, row, 0); any = true; }
        else if (viewData_->song_->HasStop(i, row)) StopTrack(i, row);   // como en Live: la escena detiene las pistas sin clip
        // (sin botón de stop en ese slot, la pista sigue con lo que sonaba)
    }
    // trk2als: una escena vacía con vueltas es un silencio que cuenta (un
    // compás por vuelta) y luego sigue o se detiene; sin vueltas, se acaba
    bool counts = any || viewData_->song_->SceneReps(row) > 0;
    scenePending_ = counts ? row : -1;
    if (!counts) sceneRow_ = -1;
}

void Player::LaunchGroup(int row, int from, int to) {
    SetSequencerMode(SM_LIVE);
    if (!isRunning_) {
        bool any = false;
        for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
            bool c = i >= from && i <= to && project_->TrackExists(i) && hasClip(viewData_, i, row);
            QueueChannel(i, c ? QM_TICKSTART : QM_NONE, row, 0);
            any |= c;
        }
        if (any) Start(PM_LIVE, false);
        return;
    }
    for (int i = from; i <= to && i < SONG_CHANNEL_COUNT; i++) {
        if (!project_->TrackExists(i)) continue;
        if (hasClip(viewData_, i, row)) {
            QueueChannel(i, QM_PHRASESTART, row, 0);
            clipFolRow_[i] = -1;
            clipFolPend_[i] = row;
        }
        else if (viewData_->song_->HasStop(i, row)) StopTrack(i, row);
    }
}

// trk2als: una vuelta de la escena = lo que dura su clip más largo
bool Player::SceneFollow(int &next, int &barsLeft) {
    if (!isRunning_ || sceneRow_ < 0 || !followActive()) return false;
    int rep = viewData_->song_->SceneReps(sceneRow_);
    if (rep <= 0) return false;
    if (viewData_->song_->SceneStops(sceneRow_)) return false;   // se detiene: no hay "la que sigue"
    next = sceneRow_ + 1;
    if (next >= SONG_ROW_COUNT) return false;
    barsLeft = rep * sceneBars(sceneRow_) - (metroStep_ - sceneStart_) / 16;
    if (barsLeft < 1) barsLeft = 1;
    return true;
}

// cuántos compases dura una vuelta del clip de esa celda (0 = no hay)
int Player::cellBars(int ch, int row) {
    if (!project_->TrackExists(ch) || !hasClip(viewData_, ch, row)) return 0;
    uchar c = viewData_->song_->data_[ch + SONG_CHANNEL_COUNT * row];
    if (isAudio(ch)) return audioBars(c);
    int ls, le;
    if (viewData_->song_->GetClipLoop(c, ls, le)) return le - ls + 1;
    return viewData_->song_->clips_->Get(c).pages;
}

int Player::sceneBars(int row) {
    int bars = 0;
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        int b = cellBars(i, row);
        if (b > bars) bars = b;
    }
    return bars > 0 ? bars : 1;
}

int Player::CellFollow(int ch, int row) {
    if (!project_->TrackExists(ch) || !hasClip(viewData_, ch, row)) return 0;
    uchar c = viewData_->song_->data_[ch + SONG_CHANNEL_COUNT * row];
    if (isAudio(ch)) {
        if (c >= MAX_SAMPLEINSTRUMENT_COUNT) return 0;
        I_Instrument *in = project_->GetInstrumentBank()->GetInstrument(c);
        Variable *v = in ? in->FindVariable(SIP_A_FOLLOW) : 0;
        return v ? v->GetInt() : 0;
    }
    return viewData_->song_->clips_->Get(c).follow;
}

void Player::SetCellFollow(int ch, int row, int f) {
    if (!project_->TrackExists(ch) || !hasClip(viewData_, ch, row)) return;
    uchar c = viewData_->song_->data_[ch + SONG_CHANNEL_COUNT * row];
    if (isAudio(ch)) {
        if (c >= MAX_SAMPLEINSTRUMENT_COUNT) return;
        I_Instrument *in = project_->GetInstrumentBank()->GetInstrument(c);
        Variable *v = in ? in->FindVariable(SIP_A_FOLLOW) : 0;
        if (v) v->SetInt(f);
        return;
    }
    viewData_->song_->clips_->Get(c).follow = (unsigned char)f;
}

// el clip que lanzaste solo ya sonó sus vueltas ('ahead' = 1: en el compás que viene)
bool Player::clipFollowDue(int ch, int ahead) {
    if (clipFolRow_[ch] < 0 || !followActive()) return false;
    int rep = CellFollow(ch, clipFolRow_[ch]) & Song::FOLLOW_COUNT;
    int bars = cellBars(ch, clipFolRow_[ch]);
    if (rep <= 0 || bars <= 0) return false;
    return (metroStep_ + ahead - clipFolStart_[ch]) / 16 >= rep * bars;
}

// trk2als: en cada uno del compás: si la escena ya sonó sus repeticiones,
// lanza la de abajo (entra en este mismo uno); y lo lanzado empieza a contar
bool Player::followActive() {
    return !followHold_ && !viewData_->song_->followOff_;
}

void Player::sceneTick() {
    // en pausa (editando, o apagadas): la cuenta no avanza
    if (sceneRow_ >= 0 && !followActive()) sceneStart_ += 16;
    else if (sceneRow_ >= 0) {
        int rep = viewData_->song_->SceneReps(sceneRow_);
        if (rep > 0 && (metroStep_ - sceneStart_) / 16 >= rep * sceneBars(sceneRow_)) {
            int next = sceneRow_ + 1;
            bool stop = viewData_->song_->SceneStops(sceneRow_);
            liveLog(stop ? "scene-stop" : "scene-next", 0, next);
            sceneRow_ = -1;
            if (stop) StopAllClips();   // trk2als: xN y stop: sonó sus vueltas y todo se detiene
            else if (next < SONG_ROW_COUNT) LaunchScene(next);
        }
    }
    if (scenePending_ >= 0) {
        sceneRow_ = scenePending_;
        scenePending_ = -1;
        sceneStart_ = metroStep_;
    }
    // trk2als: lo mismo para cada clip lanzado solo: al acabar sus vueltas se
    // detiene (stop) o entra el clip de abajo (si no hay, se detiene)
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        if (clipFolRow_[i] >= 0 && !followActive()) clipFolStart_[i] += 16;
        else if (clipFollowDue(i, 0)) {
            int row = clipFolRow_[i];
            bool stop = (CellFollow(i, row) & Song::FOLLOW_STOP) != 0;
            liveLog(stop ? "clip-stop" : "clip-next", i, row + 1);
            if (stop || !hasClip(viewData_, i, row + 1)) StopTrack(i);
            else {
                QueueChannel(i, QM_PHRASESTART, row + 1, 0);
                clipFolRow_[i] = -1;
                clipFolPend_[i] = row + 1;
            }
        }
        if (clipFolPend_[i] >= 0) {
            clipFolRow_[i] = clipFolPend_[i];
            clipFolPend_[i] = -1;
            clipFolStart_[i] = metroStep_;
        }
        // trk2als: y el clip que ya suena sin haberlo lanzado solo (le pusiste
        // las vueltas mientras sonaba, entró con una escena sin vueltas, o
        // volvió con Start): empieza a contar. Con una escena con vueltas
        // sonando en esa fila, manda la escena
        else if (liveQueueingMode_[i] == QM_NONE) {
            int playing = (mixer_->IsChannelPlaying(i) && viewData_->currentPlayChain_[i] != 0xFF)
                              ? viewData_->songPlayPos_[i] : -1;
            // (un clip con vueltas y stop hace lo suyo aunque la escena mande:
            // suena sus vueltas y se calla, mientras la escena sigue)
            int pf = playing >= 0 ? CellFollow(i, playing) : 0;
            bool ownStop = (pf & Song::FOLLOW_STOP) && (pf & Song::FOLLOW_COUNT);
            bool governed = !ownStop && sceneRow_ >= 0 && playing == sceneRow_ && viewData_->song_->SceneReps(sceneRow_) > 0;
            if (governed || playing < 0) clipFolRow_[i] = -1;
            else if (clipFolRow_[i] != playing && (CellFollow(i, playing) & Song::FOLLOW_COUNT)) {
                clipFolRow_[i] = playing;
                clipFolStart_[i] = metroStep_ >= 16 ? metroStep_ - 16 : 0;   // (se ve un compás después de entrar)
            }
        }
    }
}

void Player::EditorStart(int channel, int row) {
    if (isRunning_) { Transport(); return; }
    bool any = false;
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++)
        if (launched_[i] >= 0 && project_->TrackExists(i) && hasClip(viewData_, i, launched_[i])) any = true;
    if (any) Transport();
    else LaunchClip(channel, row);
}

// trk2als: Start dentro de un clip: lanza ESE clip. Sonando: si no es el
// que suena (ni el que espera entrar) en su pista, entra en el siguiente
// compás; si ya es él, Start para todo. Parado: arranca con él (y lo demás
// que estaba lanzado)
void Player::ClipStart(int channel, int row) {
    if (channel < 0 || channel >= SONG_CHANNEL_COUNT || !hasClip(viewData_, channel, row)) { EditorStart(channel, row); return; }
    if (!isRunning_) { TransportWith(channel, row); return; }
    bool playing = mixer_->IsChannelPlaying(channel) && viewData_->songPlayPos_[channel] == row;
    QueueingMode q = liveQueueingMode_[channel];
    bool waiting = (q == QM_PHRASESTART || q == QM_CHAINSTART || q == QM_TICKSTART) && liveQueuePosition_[channel] == row;
    if (playing || waiting) { Transport(); return; }
    LaunchClip(channel, row);
}

void Player::TransportWith(int channel, int row) {
    if (!isRunning_ && channel >= 0 && channel < SONG_CHANNEL_COUNT && hasClip(viewData_, channel, row))
        launched_[channel] = row;
    Transport();
}

void Player::Transport() {
    SetSequencerMode(SM_LIVE);
    if (isRunning_) {   // se acuerda de qué sonaba, para volver con Start
        for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
            launched_[i] = -1;
            if (mixer_->IsChannelPlaying(i)) launched_[i] = viewData_->songPlayPos_[i];
            QueueingMode q = liveQueueingMode_[i];
            if (q == QM_PHRASESTART || q == QM_CHAINSTART || q == QM_TICKSTART) launched_[i] = liveQueuePosition_[i];
            if (q == QM_PHRASESTOP || q == QM_CHAINSTOP) launched_[i] = -1;
            QueueChannel(i, QM_NONE, 0, 0);
        }
        Stop();
        return;
    }
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) {
        bool c = launched_[i] >= 0 && project_->TrackExists(i) && hasClip(viewData_, i, launched_[i]);
        QueueChannel(i, c ? QM_TICKSTART : QM_NONE, c ? launched_[i] : 0, 0);
    }
    Start(PM_LIVE, false);   // (sin nada lanzado, corre el reloj: el metrónomo, Link)
}

void Player::SetEditWindow(int channel, int clip, int from, int to) {
    if (channel < 0 || channel >= SONG_CHANNEL_COUNT) return;
    if (!isRunning_) {   // parado: ya
        editWinFrom_[channel] = from;
        editWinTo_[channel] = to;
        editWinClip_[channel] = clip;
        editPend_[channel] = false;
        return;
    }
    if (editWinClip_[channel] < 0 && !editPend_[channel])
        editPhase_[channel] = viewData_->phrasePlayPos_[channel];   // el paso del compás, desde ya
    if (clip < 0 && editWinClip_[channel] < 0) { editPend_[channel] = false; return; }   // (no había nada)
    editPendClip_[channel] = clip;
    editPendFrom_[channel] = from;
    editPendTo_[channel] = to;
    editPend_[channel] = true;
}

// lo que va a quedar (lo que espera el compás, si hay)
int Player::EditWindow(int channel, int &from, int &to) {
    if (channel < 0 || channel >= SONG_CHANNEL_COUNT) return -1;
    if (editPend_[channel]) {
        from = editPendFrom_[channel];
        to = editPendTo_[channel];
        return editPendClip_[channel];
    }
    from = editWinFrom_[channel];
    to = editWinTo_[channel];
    return editWinClip_[channel];
}

// trk2als: el loop de audio de la pista cambió (desactivado / activado): que
// se calle o vuelva a entrar en su lugar
void Player::AudioCellChanged(int channel) {
    if (channel < 0 || channel >= SONG_CHANNEL_COUNT || !isAudio(channel)) return;
    mixer_->Lock();
    mixer_->StopInstrument(channel);
    audioStarted_[channel] = false;
    mixer_->Unlock();
}

void Player::playClipStep(int channel) {
    int chain = viewData_->currentPlayChain_[channel];
    if (chain == 0xFF) return;
    Clip &clip = viewData_->song_->clips_->Get(chain);
    if (clip.off) return;   // trk2als: desactivado: corre pero no suena
    int step = viewData_->chainPlayPos_[channel] * 16 + viewData_->phrasePlayPos_[channel];
    autoStep_[channel] = step;   // para la automatización (updateAutomation)
    autoStepSlice_[channel] = sliceCount_;
    if (step == 0 || step == loopStart(channel, chain) * 16) {
        for (int v = 0; v < VOICE_COUNT; v++) voiceEnd_[channel][v] = 0;
    }

    InstrumentBank *bank = project_->GetInstrumentBank();
    int owner = project_->GetTrackInstrument(channel);
    I_Instrument *instrument = (owner >= 0) ? bank->GetInstrument(owner)
                                            : mixer_->GetLastInstrument(channel);
    if (!instrument) instrument = bank->GetInstrument(0);
    if (previewInstr_[channel]) instrument = previewInstr_[channel];   // la pre-escucha
    if (!instrument) return;
    if (owner >= 0) {
        instrumentOnChannel_[channel][0] = (owner / 16) > 9 ? 'A' - 10 + owner / 16 : '0' + owner / 16;
        instrumentOnChannel_[channel][1] = (owner % 16) > 9 ? 'A' - 10 + owner % 16 : '0' + owner % 16;
        instrumentOnChannel_[channel][2] = '\0';
    }

    float sps = SyncMaster::GetInstance()->GetPlaySampleCount();
    std::vector<TimedHit> &q = timed_[channel];
    bool any = false;
    for (size_t k = 0; k < clip.notes.size(); k++) {
        const ClipNote &n = clip.notes[k];
        if (n.start != step || n.off) continue;   // (desactivada: no suena)
        int note = n.pitch + project_->GetTranspose();
        if (note < 0 || note > 127) continue;
        double start = n.tick / 4.0;      // en sextos de paso (rebanadas)
        // trk2als: swing (como el Move): las semicorcheas a contratiempo, más tarde
        if (n.start % 2 == 1) {
            int sw = project_->FindVariable(VAR_SWING)->GetInt();
            if (sw > 50) start += (sw - 50) / 50.0 * 6.0;
        }
        double full = n.len * 6.0;
        double span = full - n.cut / 4.0;   // trk2als: lo grabado en vivo dura lo que se tocó
        if (span < 0.5) span = 0.5;
        unsigned long startSlice = sliceCount_ + (unsigned long)start;
        // la voz: la que ya terminó o, si no hay, la que acaba antes
        // (las voces que diga la caja VOCES del Sampler; 1 = mono)
        int nv = VOICE_COUNT;
        if (instrument->GetType() == IT_SAMPLE) nv = ((SampleInstrument *)instrument)->MaxVoices();
        if (nv > VOICE_COUNT) nv = VOICE_COUNT;
        // (trk2als: primero una que no estés tocando en vivo)
        int v = -1;
        for (int i = 0; i < nv && v < 0; i++)
            if (voiceEnd_[channel][i] <= startSlice && liveNote_[channel][i] < 0) v = i;
        for (int i = 0; i < nv && v < 0; i++)
            if (voiceEnd_[channel][i] <= startSlice) v = i;
        if (v < 0) {
            v = 0;
            for (int i = 1; i < nv; i++)
                if (voiceEnd_[channel][i] < voiceEnd_[channel][v]) v = i;
        }
        // trk2als: slice es mono (como en Live): siempre la voz 0, la nueva
        // rebanada le quita la voz a la anterior (también en el mismo paso)
        if (nv <= 1) v = 0;
        // lo pendiente de esa voz desde aquí ya no va
        bool endsHere = false;   // trk2als: la anterior acaba justo donde empieza esta (pegadas)
        for (size_t j = 0; j < q.size();) {
            if (q[j].voice == v && q[j].at >= startSlice) {
                if (q[j].note == 0xFF && q[j].at == startSlice) endsHere = true;
                q.erase(q.begin() + j);
            } else j++;
        }
        // trk2als: pegadas, no encimadas: el acid vuelve a disparar en vez de
        // deslizarse (el glide las sigue tomando como legato, igual que antes)
        if (v == 0) SampleInstrument::SetChannelEnded(mixer_->Phys(channel), endsHere);
        bool newInstrument = (v == 0) && (mixer_->GetLastInstrument(channel) != instrument);
        for (int h = 0; h < n.rat; h++) {
            double at = start + full * h / n.rat;
            int vel = n.vel;
            if (n.rat > 1 && n.ramp) {   // rampa: los golpes crecen o se apagan
                float amt = 0.2f * (n.ramp > 0 ? n.ramp : -n.ramp);
                float f = n.ramp > 0 ? 1 - amt * (n.rat - 1 - h) / (n.rat - 1)
                                     : 1 - amt * h / (n.rat - 1);
                vel = int(n.vel * f + 0.5f);
                if (vel < 1) vel = 1;
            }
            if (at == 0) {   // en la rejilla: ya
                startClipNote(channel, v, instrument, (unsigned char)note, vel, newInstrument);
                continue;
            }
            TimedHit t;
            int whole = int(at);
            t.at = sliceCount_ + whole;
            t.delay = int((at - whole) * sps);
            t.voice = v;
            t.note = (unsigned char)note;
            t.vel = vel;
            t.instr = instrument;
            t.retrig = h > 0;
            q.push_back(t);
        }
        // el corte, recorrido con el nudge
        TimedHit off;
        off.at = sliceCount_ + (unsigned long)(start + span + 0.5);
        off.delay = 0;
        off.voice = v;
        off.note = 0xFF;
        off.vel = -1;
        off.instr = 0;
        off.retrig = false;
        q.push_back(off);
        voiceEnd_[channel][v] = off.at;
        any = true;
    }
    if (any && instrument->GetTableAutomation()) {
        TablePlayback &tpb = TablePlayback::GetTablePlayback(channel);
        TablePlayerChange tpc;
        tpc.timeToLive_ = timeToLive_[channel];
        tpb.ProcessStep(tpc);
        timeToLive_[channel] = tpc.timeToLive_;
    }
}

void Player::startClipNote(int channel, int voice, I_Instrument *instrument,
                           unsigned char note, int vel, bool newInstrument) {
    {   // trk2als: enviar MIDI: la nota sale también por MIDI (y suena aquí)
        int mch = midiTrackCh(channel);
        if (mch >= 0) {
            if (liveCall_) {   // tocada en el teclado: sale ya
                if (liveMidi_[channel][note]) {
                    unsigned char off[3] = {(unsigned char)(0x80 | (liveMidi_[channel][note] - 1)), note, 0};
                    MidiOut::Send(off, 3, 0);
                }
                unsigned char on[3] = {(unsigned char)(0x90 | mch), note, (unsigned char)(vel < 1 ? 1 : vel > 127 ? 127 : vel)};
                MidiOut::Send(on, 3, 0);
                liveMidi_[channel][note] = (unsigned char)(mch + 1);
            } else midiNoteOn(channel, voice, mch, note, vel, 0);
        }
    }
    // trk2als: una nota sin pad en un kit no hace nada (antes cortaba el golpe
    // que sonaba: un click chiquito en el bombo)
    if (kitMiss(instrument, note)) return;
    SampleInstrument::SetChannelSync(mixer_->Phys(channel), false);
    if (voice != 0) {
        mixer_->StartVoice(channel, instrument, voice, note, vel);
        return;
    }
    mixer_->StopInstrument(channel);
    mixer_->StartInstrument(channel, instrument, note, newInstrument);
    instrument->ProcessCommand(mixer_->Phys(channel), I_CMD_MVEL, (ushort)(vel * 2));
    TablePlayback &tpb = TablePlayback::GetTablePlayback(channel);
    int instrTable = instrument->GetTable();
    if (instrTable != VAR_OFF && newInstrument) {
        Table &table = TableHolder::GetInstance()->GetTable(instrTable);
        tpb.Start(instrument, table, instrument->GetTableAutomation());
    } else if (newInstrument) {
        tpb.Stop();
    }
}

/********************************************************
 trk2als: automatización. En cada rebanada (1/6 de paso) cada lane del clip
 que suena le dice al instrumento de la pista cuánto vale su parámetro. El
 instrumento no cambia su valor guardado: al parar o al pasar a un clip sin
 esa lane, vuelve a sonar como estaba ("no ha pasado nada").
 ********************************************************/

SampleInstrument *Player::trackSampler(int channel) {
    int owner = project_->GetTrackInstrument(channel);
    if (owner < 0) return 0;
    I_Instrument *in = project_->GetInstrumentBank()->GetInstrument(owner);
    if (!in || in->GetType() != IT_SAMPLE) return 0;
    return (SampleInstrument *)in;
}

// trk2als: una curva mueve una perilla del instrumento o de un efecto de la pista
static void autoSet(SampleInstrument *si, int ch, unsigned int id, int v) {
    int s, p;
    if (InsertFx::IsParamId(id, s, p)) InsertFx::SetAuto(ch, s, p, v);
    else if (id == (unsigned int)SIP_P_SEND0 || id == (unsigned int)SIP_P_SEND1)
        InsertFx::SetSendAuto(ch, id == (unsigned int)SIP_P_SEND1 ? 1 : 0, v);   // los envíos de la pista
    else if (id == (unsigned int)SIP_P_VOL) InsertFx::SetSendAuto(ch, 2, v);   // el volumen de la pista
    else if (si) si->SetAutomated(id, v);
}

static void autoClear(SampleInstrument *si, int ch, unsigned int id) {
    int s, p;
    if (InsertFx::IsParamId(id, s, p)) InsertFx::ClearAuto(ch, s, p);
    else if (id == (unsigned int)SIP_P_SEND0 || id == (unsigned int)SIP_P_SEND1)
        InsertFx::ClearSendAuto(ch, id == (unsigned int)SIP_P_SEND1 ? 1 : 0);
    else if (id == (unsigned int)SIP_P_VOL) InsertFx::ClearSendAuto(ch, 2);
    else if (si) si->ClearAutomated(id);
}

void Player::clearAutomation(int channel) {
    for (size_t k = 0; k < autoApplied_[channel].size(); k++)
        autoClear(autoInstr_[channel], channel, autoApplied_[channel][k]);
    autoApplied_[channel].clear();
    autoInstr_[channel] = 0;
    autoOverride_[channel].clear();
    autoLastPos_[channel] = -1;
}

void Player::OverrideAutomation(int ch, unsigned int id) {
    if (ch < 0 || ch >= SONG_CHANNEL_COUNT) return;
    std::vector<unsigned int> &o = autoOverride_[ch];
    for (size_t k = 0; k < o.size(); k++)
        if (o[k] == id) return;
    o.push_back(id);
    autoClear(autoInstr_[ch], ch, id);   // ya suena lo de la mano
}

void Player::ReleaseOverride(int ch, unsigned int id) {
    if (ch < 0 || ch >= SONG_CHANNEL_COUNT) return;
    std::vector<unsigned int> &o = autoOverride_[ch];
    for (size_t k = 0; k < o.size(); k++)
        if (o[k] == id) { o.erase(o.begin() + k); return; }
}

void Player::updateAutomation() {
    for (int ch = 0; ch < SONG_CHANNEL_COUNT; ch++) {
        int chain = viewData_->currentPlayChain_[ch];
        bool audio = isAudio(ch);
        bool playing = mixer_->IsChannelPlaying(ch) && chain != 0xFF &&
                       viewData_->currentPlayPhrase_[ch] == (audio ? AUDIO_PHRASE : CLIP_PHRASE);
        // la pre-escucha en el clip también lleva la automatización del clip
        // (trk2als: en una pista de audio, el instrumento es el loop que suena)
        SampleInstrument *si = 0;
        if (playing && audio) {
            I_Instrument *ai = project_->GetInstrumentBank()->GetInstrument(chain);
            if (ai && ai->GetType() == IT_SAMPLE) si = (SampleInstrument *)ai;
        } else if (playing)
            si = previewInstr_[ch] ? (SampleInstrument *)previewInstr_[ch] : trackSampler(ch);
        if (si != autoInstr_[ch]) clearAutomation(ch);
        if (!si) continue;
        autoInstr_[ch] = si;
        Clip &clip = audio ? viewData_->song_->audioClips_->Get(chain) : viewData_->song_->clips_->Get(chain);
        int sub = int(sliceCount_ - autoStepSlice_[ch]);
        if (sub < 0) sub = 0;
        if (sub > 5) sub = 5;
        int pos = autoStep_[ch] * CLIP_TICKS + sub * (CLIP_TICKS / 6);
        // el clip volvió a empezar: lo que se movió a mano vuelve a la lane
        if (pos < autoLastPos_[ch]) autoOverride_[ch].clear();
        autoLastPos_[ch] = pos;
        std::vector<unsigned int> now;
        for (size_t l = 0; l < clip.lanes.size(); l++) {
            const AutoLane &lane = clip.lanes[l];
            if (lane.pad >= 0) continue;   // los pads del kit: más adelante
            bool manual = false;
            for (size_t k = 0; k < autoOverride_[ch].size() && !manual; k++)
                manual = (autoOverride_[ch][k] == lane.target);
            if (manual) continue;
            int v;
            if (!lane.ValueAt(pos, v)) continue;
            autoSet(si, ch, lane.target, v);
            now.push_back(lane.target);
        }
        // lo que se aplicaba y este clip ya no automatiza vuelve a su valor
        for (size_t k = 0; k < autoApplied_[ch].size(); k++) {
            bool still = false;
            for (size_t j = 0; j < now.size() && !still; j++) still = (now[j] == autoApplied_[ch][k]);
            if (!still) autoClear(si, ch, autoApplied_[ch][k]);
        }
        autoApplied_[ch] = now;
    }
}

int Player::ClipTickPos(int channel) {
    if (!isRunning_ || channel < 0 || channel >= SONG_CHANNEL_COUNT) return -1;
    if (!mixer_->IsChannelPlaying(channel)) return -1;
    if (viewData_->currentPlayChain_[channel] == 0xFF ||
        viewData_->currentPlayPhrase_[channel] != (isAudio(channel) ? AUDIO_PHRASE : CLIP_PHRASE)) return -1;
    int sub = int(sliceCount_ - autoStepSlice_[channel]);
    if (sub < 0) sub = 0;
    if (sub > 5) sub = 5;
    return autoStep_[channel] * CLIP_TICKS + sub * (CLIP_TICKS / 6);
}

/************************************************************
 trk2als: Ableton Link
 ************************************************************/

// lo que tarda en oírse lo que se calcula ahora (segundos)
// trk2als: lo que tarda en oírse lo que se calcula ahora, para el MIDI que sale
// (el de Link, sin su desfase a mano; RELOJOFS en config.xml, en ms, por si hace falta)
// trk2als: la hora en que se oye esta rebanada: su muestra exacta + un ancla
// (reloj de pared - muestras) que se ajusta despacito, para que el MIDI salga
// parejo aunque el audio se calcule a ratos
void Player::midiAnchorTick() {
    double sr = Audio::GetInstance()->GetSampleRate();
    if (sr <= 0) sr = 44100;
    double now = MidiOut::NowSec();
    double S = g_renderedSamples / sr;
    double est = now + midiLatency() - S;
    if (!midiAnchorOk_ || fabs(est - midiAnchor_) > 0.05) midiAnchor_ = est;
    else midiAnchor_ += 0.1 * (est - midiAnchor_);
    midiAnchorOk_ = true;
}

double Player::midiAt(int delaySamples) {
    double sr = Audio::GetInstance()->GetSampleRate();
    if (sr <= 0) sr = 44100;
    if (!midiAnchorOk_) midiAnchorTick();
    return (g_renderedSamples + (delaySamples > 0 ? delaySamples : 0)) / sr + midiAnchor_;
}

int Player::midiTrackCh(int channel) {
    if (!project_) return -1;
    return project_->GetTrackMidiOut(channel) - 1;
}

void Player::midiNoteOn(int channel, int voice, int mch, int note, int vel, int delay) {
    if (channel < 0 || channel >= SONG_CHANNEL_COUNT || voice < 0 || voice >= VOICE_COUNT) return;
    if (note < 0 || note > 127) return;
    midiNoteOff(channel, voice, delay);   // (la voz que se reusa: su nota se suelta)
    if (mixer_->IsChannelMuted(channel)) return;   // pista callada: no sale
    if (mch < 0 || mch > 15) return;
    if (vel < 1) vel = 1;
    if (vel > 127) vel = 127;
    unsigned char on[3] = {(unsigned char)(0x90 | mch), (unsigned char)note, (unsigned char)vel};
    MidiOut::SendAt(on, 3, midiAt(delay));
    midiOn_[channel][voice] = note;
    midiOnCh_[channel][voice] = (unsigned char)(mch + 1);
    midiLastNote_[channel] = note; midiLastVel_[channel] = vel; midiSerial_[channel]++;
}

void Player::midiNoteOff(int channel, int voice, int delay) {
    if (channel < 0 || channel >= SONG_CHANNEL_COUNT || voice < 0 || voice >= VOICE_COUNT) return;
    if (midiOn_[channel][voice] < 0) return;
    unsigned char off[3] = {(unsigned char)(0x80 | (midiOnCh_[channel][voice] - 1)),
                            (unsigned char)midiOn_[channel][voice], 0};
    MidiOut::SendAt(off, 3, midiAt(delay));
    midiOn_[channel][voice] = -1;
    midiOnCh_[channel][voice] = 0;
}

// now: ya (al parar se manda cuando se oye el final, como el Stop del reloj)
void Player::midiAllOff(int channel, bool now) {
    for (int v = 0; v < VOICE_COUNT; v++) {
        if (midiOn_[channel][v] < 0) continue;
        unsigned char off[3] = {(unsigned char)(0x80 | (midiOnCh_[channel][v] - 1)),
                                (unsigned char)midiOn_[channel][v], 0};
        if (now) MidiOut::SendAt(off, 3, midiAt(0));
        else MidiOut::Send(off, 3, midiLatency());
        midiOn_[channel][v] = -1;
        midiOnCh_[channel][v] = 0;
    }
}

// cada rebanada: una pista callada, detenida o que ya no es MIDI externo
// suelta sus notas (si no, se quedaban pegadas en el aparato)
void Player::midiHousekeep() {
    for (int ch = 0; ch < SONG_CHANNEL_COUNT; ch++) {
        bool any = false;
        for (int v = 0; v < VOICE_COUNT; v++) if (midiOn_[ch][v] >= 0) any = true;
        if (!any) continue;
        bool keep = mixer_->IsChannelPlaying(ch) && !mixer_->IsChannelMuted(ch);
        if (keep && midiTrackCh(ch) < 0) keep = false;   // se le quitó enviar MIDI
        if (!keep) midiAllOff(ch, true);
    }
}

bool Player::MidiLastNote(int channel, int &note, int &vel, unsigned long &serial) {
    if (channel < 0 || channel >= SONG_CHANNEL_COUNT) return false;
    note = midiLastNote_[channel]; vel = midiLastVel_[channel]; serial = midiSerial_[channel];
    return note >= 0;
}

double Player::midiLatency() {
    double l = linkLatency();
    if (project_) l -= project_->FindVariable(VAR_LINKOFS)->GetInt() / 1000.0;
    static double ofs = -1e9;
    if (ofs < -1e8) {
        const char *o = Config::GetInstance()->GetValue("RELOJOFS");
        ofs = o ? atof(o) / 1000.0 : 0.0;
    }
    l += ofs;
    return l < 0 ? 0 : l;
}

double Player::linkLatency() {
    // lo que tarda en oírse lo que se calcula ahora: la fila del driver
    // (medida, suavizada) + un bloque del dispositivo + el desfase a mano.
    // La fila puede crecer sola (cuando la consola se atrasa y mete
    // silencio), así que se mide en vez de suponerla
    static double dev = -1;
    double sr = Audio::GetInstance()->GetSampleRate();
    if (sr <= 0) sr = 44100;
    if (dev < 0) {
        Config *c = Config::GetInstance();
        const char *b = c->GetValue("AUDIOBUFFERSIZE");
        const char *o = c->GetValue("LINKOFFSET");   // ms, por si hace falta en config
        int buf = b ? atoi(b) : 1024;
        dev = 1.0 * buf / sr + (o ? atof(o) / 1000.0 : 0.0);
    }
    AudioDriver *d = AudioDriver::Current();
    if (d) {
        double q = d->QueuedFrames();
        if (q < 0 || q > sr) q = linkQueue_ > 0 ? linkQueue_ : 0;   // (un valor absurdo no entra: más de 1 s de fila no existe)
        if (linkQueue_ < 0) linkQueue_ = q;
        linkQueue_ += 0.3 * (q - linkQueue_);   // apenas suavizada
    }
    double ofs = project_ ? project_->FindVariable(VAR_LINKOFS)->GetInt() / 1000.0 : 0.0;
    return (linkQueue_ > 0 ? linkQueue_ / sr : 0.0) + dev + ofs;
}

void Player::linkStart() {
    linkWait_ = false;
    linkSlices_ = 0;
    linkInteg_ = 0;
    double beat, tempo;
    bool playing;
    if (!LinkBridge::AudioState(g_renderedSamples, linkLatency(), beat, tempo, playing)) return;
    // el siguiente compás (si casi estamos en uno, ese mismo)
    linkOrigin_ = ceil((beat - 0.02) / 4.0) * 4.0;
    linkWait_ = true;
    if (linkStartStop_ && !linkRemoteStart_) LinkBridge::SetPlaying(true);
    linkRemoteStart_ = false;
}

// cada rebanada (1/24 de tiempo). El tempo exacto de la sesión va a todo
// (instrumentos incluidos); la fase se corrige solo con el largo de la
// rebanada, poquito a poco (máximo 3%), así no cambia cómo suena nada: solo
// se recorre cuándo arrancan las notas. Devuelve false mientras espera el compás
// trk2als: el hilo del audio no escribe en el log (si la tarjeta está ocupada
// copiando samples, escribir lo detenía y se oían huecos): deja la línea y
// la interfaz la escribe (LinkPoll)
static char g_linkDbg[4][320];
static volatile int g_linkDbgW = 0, g_linkDbgR = 0;
static void linkDbg(const char *fmt, ...) {
    int next = (g_linkDbgW + 1) % 4;
    if (next == g_linkDbgR) return;   // lleno: se pierde esta línea
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_linkDbg[g_linkDbgW], sizeof(g_linkDbg[0]), fmt, ap);
    va_end(ap);
    __sync_synchronize();
    g_linkDbgW = next;
}

bool Player::linkSlice(SyncMaster *sync) {
    double beat, tempo;
    bool playing;
    if (!LinkBridge::AudioState(g_renderedSamples, linkLatency(), beat, tempo, playing) || tempo <= 0)
        return true;
    sync->SetTempoExact((float)tempo);
    float base = sync->GetPlaySampleCount();
    // si la consola no reproduce a la frecuencia que creemos, el largo de la
    // rebanada se calcula con la que de verdad usa (medida contra Link)
    double sr = Audio::GetInstance()->GetSampleRate();
    double real = LinkBridge::MeasuredSampleRate();
    if (sr > 0 && real > sr * 0.8 && real < sr * 1.25) base = (float)(base * real / sr);
    if (linkResync_ && !linkWait_) {
        // la sesión de Link en el mismo punto del compás que nosotros: se
        // espera (la música se detiene ahí, como mucho un compás) y sigue
        linkResync_ = false;
        double here = ((barSlice_ + (firstPlayCycle_ ? 0 : 1)) % 96) / 24.0;   // la que va a sonar
        double ph = fmod(beat, 4.0);
        if (ph < 0) ph += 4.0;
        double d = here - ph;
        while (d < 0) d += 4.0;
        while (d >= 4.0) d -= 4.0;
        if (getenv("TRK_LINKDBG"))
            linkDbg("REENGANCHE al compás de la sesión: espera %.2f tiempos", d < 0.04 || d > 3.96 ? 0.0 : d);
        if (d < 0.04 || d > 3.96) {   // ya casi: sin esperar
            linkOrigin_ = beat + (d > 2 ? d - 4.0 : d) - linkSlices_ / 24.0;
        } else {
            linkOrigin_ = beat + d;
            linkWait_ = true;
        }
        linkInteg_ = 0;
    }
    if (linkWait_) {
        if (beat < linkOrigin_ - 0.5 / 24.0) return false;
        linkWait_ = false;
        linkSlices_ = 0;
        linkInteg_ = 0;
    }
    double err = (beat - linkOrigin_) - linkSlices_ / 24.0;   // + = vamos atrás
    if (err > 0.5 || err < -0.5) {   // saltó (alguien movió la sesión): al compás
        if (getenv("TRK_LINKDBG"))
            linkDbg("saltó: error %+.3f tiempos", err);
        linkOrigin_ = beat - linkSlices_ / 24.0;   // por ahora sin corregir...
        err = 0;
        linkInteg_ = 0;
        linkResync_ = true;                         // ...y en la siguiente, en fase
    }
    // integral lento (la tarjeta de sonido y el reloj de Link no van exactos)
    linkInteg_ += 0.002 * err;
    if (linkInteg_ > 0.005) linkInteg_ = 0.005;
    if (linkInteg_ < -0.005) linkInteg_ = -0.005;
    double c = 0.35 * err + linkInteg_;
    if (c > 0.03) c = 0.03;
    if (c < -0.03) c = -0.03;
    sync->SetPlaySampleCount((float)(base * (1.0 - c)));
    static int dbg = -1;   // TRK_LINKDBG=1 ("Probar Link"): cómo va, una vez por tiempo
    if (dbg < 0) dbg = getenv("TRK_LINKDBG") ? 1 : 0;
    if (dbg && linkSlices_ % 24 == 0)
        linkDbg("t=%.0f tempo=%.2f error=%+.4f corr=%+.4f integ=%+.5f sr=%.0f medido=%.0f "
                   "adelanto=%.1fms latencia=%.1fms fila=%d huecos=%d apps=%d",
                   linkSlices_ / 24.0, tempo, err, c, linkInteg_, sr, real,
                   LinkBridge::FilterAheadMs(), linkLatency() * 1000.0,
                   AudioDriver::Current() ? AudioDriver::Current()->QueuedFrames() : -1,
                   (int)AudioDriver::underruns_, LinkBridge::Peers());
    linkSlices_++;
    return true;
}

// hilo de la interfaz: prende/apaga según el proyecto, y pasa el tempo y el
// play/stop en los dos sentidos
// el desfase de Link es de la consola (su audio y su red), no del proyecto:
// se guarda en chancho6/linkoffset.txt y vale para todos los proyectos
static int linkOffsetFile(bool write, int value) {
    std::string path = Path("bin:linkoffset.txt").GetPath();
    if (write) {
        std::ofstream o(path.c_str());
        o << value << "\n";
        return value;
    }
    std::ifstream i(path.c_str());
    int v = 0;
    if (!(i >> v)) v = 0;
    return v;
}

void Player::LinkPoll() {
    while (g_linkDbgR != g_linkDbgW) {   // lo que dejó el hilo del audio
        Trace::Log("LINK", "%s", g_linkDbg[g_linkDbgR]);
        __sync_synchronize();
        g_linkDbgR = (g_linkDbgR + 1) % 4;
    }
    if (!project_) {   // sin proyecto (en la lista de proyectos): Link apagado
        if (LinkBridge::Enabled()) LinkBridge::Enable(false);
        return;
    }
    {
        static Project *seen = 0;
        static int saved = 0x7FFF;
        if (saved == 0x7FFF) saved = linkOffsetFile(false, 0);
        Variable *ofs = project_->FindVariable(VAR_LINKOFS);
        if (project_ != seen) {          // proyecto recién abierto: el desfase guardado
            seen = project_;
            ofs->SetInt(saved);
        } else if (ofs->GetInt() != saved) {   // lo cambiaron: se guarda
            saved = linkOffsetFile(true, ofs->GetInt());
        }
    }
    int mode = project_->FindVariable(VAR_LINK)->GetInt();
    bool on = mode > 0;
    if (on != LinkBridge::Enabled()) {
        LinkBridge::Enable(on);
        Trace::Log("LINK", on ? "prendido" : "apagado");
        linkLastTempo_ = -1;
        linkSeenPlaying_ = false;
        // trk2als: prendido con la música andando: en un momento (cuando ya
        // encontró la sesión) se pone en fase con ella
        if (on && isRunning_) linkResyncAt_ = System::GetInstance()->GetClock() + 1500;
        linkPeersSeen_ = -1;
    }
    if (on) {
        // llegó alguien a la sesión con la música andando: también en fase
        int peers = LinkBridge::Peers();
        if (linkPeersSeen_ >= 0 && peers > linkPeersSeen_ && isRunning_ && !linkResyncAt_)
            linkResyncAt_ = System::GetInstance()->GetClock() + 1000;
        linkPeersSeen_ = peers;
        if (linkResyncAt_ && System::GetInstance()->GetClock() >= linkResyncAt_) {
            linkResyncAt_ = 0;
            if (isRunning_) {
                Trace::Log("LINK", "en fase con la sesión (al compás)");
                linkResync_ = true;
            }
        }
    }
    linkStartStop_ = mode == 2;
    if (!on) return;
    LinkBridge::EnableStartStop(linkStartStop_);
    int proj = project_->GetTempo();
    double lt = LinkBridge::Tempo();
    if (linkLastTempo_ < 0) {               // recién prendido: manda la sesión si ya hay alguien
        if (LinkBridge::Peers() == 0) LinkBridge::SetTempo(proj);
        linkLastTempo_ = proj;
    } else if (proj != linkLastTempo_) {    // lo cambiaron aquí
        LinkBridge::SetTempo(proj);
        linkLastTempo_ = proj;
    } else if (fabs(lt - proj) >= 0.5) {    // lo cambiaron allá
        int t = (int)(lt + 0.5);
        if (t < 20) t = 20;   // trk2als: el rango de Live
        if (t > 999) t = 999;
        project_->FindVariable(VAR_TEMPO)->SetInt(t);
        linkLastTempo_ = t;
    }
    if (linkStartStop_) {
        bool lp = LinkBridge::IsPlaying();
        if (lp != linkSeenPlaying_) {
            linkSeenPlaying_ = lp;
            if (lp && !isRunning_) {
                linkRemoteStart_ = true;
                OnSongStartButton(0, SONG_CHANNEL_COUNT - 1, false, false);
            } else if (!lp && isRunning_) {
                linkRemoteStop_ = true;
                Stop();
            }
        }
    }
}

int Player::LinkPeers() { return LinkBridge::Peers(); }
bool Player::LinkOn() { return LinkBridge::Enabled(); }

int Player::Phys(int track) { return mixer_->Phys(track); }

// trk2als: borrar una pista, también con la música andando. Lo que suena en
// las pistas de la derecha no se toca: siguen en su canal de audio y solo
// cambia el mapa pista -> canal; lo que el reproductor lleva por pista se
// recorre junto con ellas
void Player::RemoveTrack(int ch) {
    if (ch < 0 || ch >= SONG_CHANNEL_COUNT || !project_) return;
    mixer_->Lock();
    // callar la pista que se va
    mixer_->ChokeChannel(ch);
    mixer_->StopChannel(ch);
    timed_[ch].clear();
    clearAutomation(ch);
    TablePlayback::GetTablePlayback(ch).Stop();
    const int L = SONG_CHANNEL_COUNT - 1;
    for (int c = ch; c < L; c++) {
        memcpy(instrumentOnChannel_[c], instrumentOnChannel_[c + 1], 3);
        liveQueuePosition_[c] = liveQueuePosition_[c + 1];
        liveQueueingMode_[c] = liveQueueingMode_[c + 1];
        liveQueueChainPosition_[c] = liveQueueChainPosition_[c + 1];
        timeToLive_[c] = timeToLive_[c + 1];
        timeToStart_[c] = timeToStart_[c + 1];
        audioStarted_[c] = audioStarted_[c + 1];
        timed_[c].swap(timed_[c + 1]);
        for (int v = 0; v < 4; v++) voiceEnd_[c][v] = voiceEnd_[c + 1][v];
        autoStep_[c] = autoStep_[c + 1];
        autoStepSlice_[c] = autoStepSlice_[c + 1];
        autoInstr_[c] = autoInstr_[c + 1];
        autoApplied_[c].swap(autoApplied_[c + 1]);
        if (viewData_) {
            viewData_->songPlayPos_[c] = viewData_->songPlayPos_[c + 1];
            viewData_->currentPlayChain_[c] = viewData_->currentPlayChain_[c + 1];
            viewData_->chainPlayPos_[c] = viewData_->chainPlayPos_[c + 1];
            viewData_->currentPlayPhrase_[c] = viewData_->currentPlayPhrase_[c + 1];
            viewData_->phrasePlayPos_[c] = viewData_->phrasePlayPos_[c + 1];
        }
    }
    memset(instrumentOnChannel_[L], ' ', 3);
    liveQueuePosition_[L] = 0;
    liveQueueingMode_[L] = QM_NONE;
    liveQueueChainPosition_[L] = 0;
    timeToLive_[L] = timeToStart_[L] = 0;
    audioStarted_[L] = false;
    timed_[L].clear();
    for (int v = 0; v < 4; v++) voiceEnd_[L][v] = 0;
    autoStep_[L] = 0;
    autoStepSlice_[L] = sliceCount_;
    autoInstr_[L] = 0;
    autoApplied_[L].clear();
    if (viewData_) {
        viewData_->songPlayPos_[L] = 0;
        viewData_->currentPlayChain_[L] = 0xFF;
        viewData_->chainPlayPos_[L] = 0;
        viewData_->currentPlayPhrase_[L] = 0xFF;
        viewData_->phrasePlayPos_[L] = 0;
    }
    mixer_->RemoveTrack(ch);
    Groove::GetInstance()->RemoveChannel(ch);
    UIController::GetInstance()->RemoveChannel(ch);
    project_->DeleteTrack(ch);   // la canción, sus clips y su instrumento
    mixer_->Unlock();
}

void Player::SetPreviewInstrument(int ch, I_Instrument *in) {
    if (ch < 0 || ch >= SONG_CHANNEL_COUNT) return;
    mixer_->Lock();
    if (previewInstr_[ch] != in) {
        // lo que sonaba (con el de antes) se calla: el que entra empieza limpio
        mixer_->ChokeChannel(ch);
        mixer_->StopInstrument(ch);
        timed_[ch].clear();
        TablePlayback::GetTablePlayback(ch).Stop();
        clearAutomation(ch);
        previewInstr_[ch] = in;
    }
    mixer_->Unlock();
}

I_Instrument *Player::GetPreviewInstrument(int ch) {
    return (ch >= 0 && ch < SONG_CHANNEL_COUNT) ? previewInstr_[ch] : 0;
}

void Player::KillInstrument(I_Instrument *in) {
    if (!in) return;
    mixer_->Lock();
    mixer_->KillInstrument(in);
    for (int ch = 0; ch < SONG_CHANNEL_COUNT; ch++) {
        if (previewInstr_[ch] == in) previewInstr_[ch] = 0;
        if (autoInstr_[ch] == in) clearAutomation(ch);
        std::vector<TimedHit> &q = timed_[ch];
        for (size_t k = 0; k < q.size();) {
            if (q[k].instr == in) q.erase(q.begin() + k);
            else k++;
        }
    }
    mixer_->Unlock();
}

bool Player::ClipPlaying(int ch) {
    if (!isRunning_ || !viewData_ || !project_ || ch < 0 || ch >= SONG_CHANNEL_COUNT) return false;
    if (project_->IsAudioChannel(ch)) return false;
    return viewData_->currentPlayPhrase_[ch] == CLIP_PHRASE && viewData_->currentPlayChain_[ch] != 0xFF;
}

void Player::HoldTrack(int ch, bool on) {
    if (ch < 0 || ch >= SONG_CHANNEL_COUNT) return;
    mixer_->Lock();
    if (on) {
        mixer_->ChokeChannel(ch);
        mixer_->StopInstrument(ch);
        timed_[ch].clear();
        clearAutomation(ch);
        TablePlayback::GetTablePlayback(ch).Stop();
    }
    mixer_->Hold(ch, on);
    mixer_->Unlock();
}
