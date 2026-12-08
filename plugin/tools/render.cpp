// trk2als: el sinte de Chancho sin Chancho, a un .raw (s16 estéreo 44.1 kHz,
// como sale de la consola), para compararlo con lo que suena en Chancho.
//   render <root> <preset> <bpm> <notas> <segundos> <salida.raw>
// notas: un archivo con "segundo nota velocity duración" por renglón

#include "../engine/ChanchoSynth.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <vector>
#include <algorithm>

struct Ev { long at ; int note, vel ; bool on ; } ;

int main(int argc, char **argv) {
	if (argc < 7) { fprintf(stderr, "render root preset bpm notas segundos salida.raw\n") ; return 1 ; }
	ChanchoEngine::Boot(argv[1]) ;
	ChanchoSynth s ;
	if (!s.LoadPreset(argv[2])) { fprintf(stderr, "no cargó el preset\n") ; return 1 ; }
	s.SetTempo(atof(argv[3])) ;
	std::vector<Ev> ev ;
	FILE *f = fopen(argv[4], "r") ;
	double t, d ; int n, v ;
	while (f && fscanf(f, "%lf %d %d %lf", &t, &n, &v, &d) == 4) {
		ev.push_back({(long)(t * 44100), n, v, true}) ;
		ev.push_back({(long)((t + d) * 44100), n, 0, false}) ;
	}
	if (f) fclose(f) ;
	std::stable_sort(ev.begin(), ev.end(), [](const Ev &a, const Ev &b) { return a.at < b.at ; }) ;
	long total = (long)(atof(argv[5]) * 44100) ;
	FILE *o = fopen(argv[6], "wb") ;
	const int B = 512 ;
	std::vector<float> buf(B * 2) ;
	std::vector<short> s16(B * 2) ;
	size_t e = 0 ;
	for (long pos = 0; pos < total; pos += B) {
		// (las notas entran al inicio del bloque, como el teclado en Chancho)
		while (e < ev.size() && ev[e].at < pos + B) {
			if (ev[e].on) s.NoteOn(ev[e].note, ev[e].vel) ; else s.NoteOff(ev[e].note) ;
			e++ ;
		}
		s.Render(&buf[0], B) ;
		for (int i = 0; i < B * 2; i++) {
			double x = floor(buf[i] * 32768.0) ;
			s16[i] = (short)(x > 32767 ? 32767 : x < -32768 ? -32768 : x) ;
		}
		fwrite(&s16[0], sizeof(short), B * 2, o) ;
	}
	fclose(o) ;
	return 0 ;
}
