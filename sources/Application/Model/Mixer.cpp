
#include "Mixer.h"
#include "Application/Utils/HexBuffers.h"
#include "Application/Mixer/InsertFx.h"
#include <string.h>

Mixer::Mixer():Persistent("MIXER")  {
	Clear() ;
} ;

Mixer::~Mixer() {
} ;

void Mixer::Clear() {

	for (int i=0;i<SONG_CHANNEL_COUNT;i++) {
		channelBus_[i]=i ;
        channelVolume_[i] = 0xFF;
        channelHPF_[i] = 0; // 0=OFF, 1=20Hz, 2=90Hz
        channelLPF_[i] = 0; // 0=OFF, else frequency in Hz (20-20000)
        channelSend_[SEND_ECO][i] = 0;
        channelSend_[SEND_REV][i] = 0;
    }
    // trk2als: los efectos de envío, de fábrica: eco de corchea con puntillo,
    // repitiendo a la mitad, medio opaco; reverb mediana, medio brillante
    fx_[FX_ECO_TIME] = 2;
    fx_[FX_ECO_BACK] = 50;
    fx_[FX_ECO_TONE] = 50;
    fx_[FX_REV_SIZE] = 50;
    fx_[FX_REV_TONE] = 60;
    for (int c = 0; c < FX_CHAINS; c++) ClearFx(c);
} ;

void Mixer::ClearFx(int c) {
    for (int s = 0; s < FX_SLOTS; s++) {
        fxType_[c][s] = 0;
        fxOff_[c][s] = 0;
        for (int p = 0; p < FX_PARAMS; p++) fxPar_[c][s][p] = 0;
    }
}

void Mixer::SetFxType(int c, int s, int type) {
    if (type < 0 || type >= InsertFx::TYPES) type = 0;
    for (int p = 0; p < FX_PARAMS; p++) fxPar_[c][s][p] = (short)InsertFx::ParamDefault(type, p);
    fxType_[c][s] = (unsigned char)type;   // (después: el audio no lee el tipo nuevo con las perillas de antes)
}

void Mixer::MoveFx(int to, int from) {
    memcpy(fxType_[to], fxType_[from], sizeof(fxType_[to]));
    memcpy(fxOff_[to], fxOff_[from], sizeof(fxOff_[to]));
    memcpy(fxPar_[to], fxPar_[from], sizeof(fxPar_[to]));
}

void Mixer::SaveContent(TiXmlNode *node) {
    saveHexBuffer(node, "BUS", (unsigned char *)channelBus_,
                  SONG_CHANNEL_COUNT);
    saveHexBuffer(node, "VOL", channelVolume_, SONG_CHANNEL_COUNT);
    saveHexBuffer(node, "HPF", channelHPF_, SONG_CHANNEL_COUNT);
    saveHexBuffer(node, "LPF", channelLPF_, SONG_CHANNEL_COUNT);
    saveHexBuffer(node, "SENDECO", channelSend_[SEND_ECO], SONG_CHANNEL_COUNT);
    saveHexBuffer(node, "SENDREV", channelSend_[SEND_REV], SONG_CHANNEL_COUNT);
    saveHexBuffer(node, "FX", fx_, FX_COUNT);
    // trk2als: los efectos de las pistas: tipo, y sus perillas (cada una +32768, en 4 hex)
    saveHexBuffer(node, "FXTYPE", &fxType_[0][0], FX_CHAINS * FX_SLOTS);
    saveHexBuffer(node, "FXOFF", &fxOff_[0][0], FX_CHAINS * FX_SLOTS);
    {
        unsigned char b[FX_CHAINS * FX_SLOTS * FX_PARAMS * 2];
        const short *v = &fxPar_[0][0][0];
        for (int i = 0; i < FX_CHAINS * FX_SLOTS * FX_PARAMS; i++) {
            unsigned short u = (unsigned short)(v[i] + 32768);
            b[2 * i] = (unsigned char)(u >> 8);
            b[2 * i + 1] = (unsigned char)(u & 0xFF);
        }
        saveHexBuffer(node, "FXPAR", b, sizeof(b));
    }
} ;

void Mixer::RestoreContent(TiXmlElement *element) {
    TiXmlElement *current = element->FirstChildElement();
    while (current) {
        const char *value = current->Value();
        if (!strcmp("BUS", value)) {
            restoreHexBuffer(current, (unsigned char *)channelBus_);
        } else if (!strcmp("VOL", value)) {
            restoreHexBuffer(current, channelVolume_);
        } else if (!strcmp("HPF", value)) {
            restoreHexBuffer(current, channelHPF_);
        } else if (!strcmp("LPF", value)) {
            restoreHexBuffer(current, (unsigned char *)channelLPF_);
        } else if (!strcmp("SENDECO", value)) {
            restoreHexBuffer(current, channelSend_[SEND_ECO]);
        } else if (!strcmp("SENDREV", value)) {
            restoreHexBuffer(current, channelSend_[SEND_REV]);
        } else if (!strcmp("FX", value)) {
            restoreHexBuffer(current, fx_);
        } else if (!strcmp("FXTYPE", value)) {
            restoreHexBuffer(current, &fxType_[0][0]);
        } else if (!strcmp("FXOFF", value)) {
            restoreHexBuffer(current, &fxOff_[0][0]);
        } else if (!strcmp("FXPAR", value)) {
            unsigned char b[FX_CHAINS * FX_SLOTS * FX_PARAMS * 2];
            memset(b, 0x80, sizeof(b));
            restoreHexBuffer(current, b);
            short *v = &fxPar_[0][0][0];
            for (int i = 0; i < FX_CHAINS * FX_SLOTS * FX_PARAMS; i++)
                v[i] = (short)(int((b[2 * i] << 8) | b[2 * i + 1]) - 32768);
        }
        current = current->NextSiblingElement();
    }
    // trk2als: cada pista suena en su bus (los medidores lo dan por hecho);
    // proyectos guardados tras borrar pistas traían el ruteo recorrido
    for (int i = 0; i < SONG_CHANNEL_COUNT; i++) channelBus_[i] = i;
}
