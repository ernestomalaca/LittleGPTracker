// trk2als: las escalas de Ableton Live (las del Push / Live 12), en su orden:
// el índice - 1 es el "Name" de ScaleInformation en el .als. La 0 = sin escala.
#ifndef SCALE_VIEW_H
#define SCALE_VIEW_H

const int scaleCount = 36;
const int scaleNoteCount = 12;
extern const char *scaleNames[scaleCount];
extern const char *scaleNotes[scaleNoteCount];
extern const bool scaleSteps[scaleCount][scaleNoteCount];

// ¿la nota está en la escala con esa raíz? (escala 0: todas)
inline bool InScale(int scale, int root, int note) {
    if (scale <= 0 || scale >= scaleCount) return true;
    return scaleSteps[scale][((note - root) % 12 + 12) % 12];
}

// trk2als: la nota movida d grados de la escala (escala 0: semitonos). Una
// nota fuera de la escala se mueve junto con la de la escala que tiene abajo
inline int ScaleShift(int scale, int root, int note, int d) {
    if (d == 0) return note;
    int n;
    if (scale <= 0 || scale >= scaleCount) n = note + d;
    else {
        int base = note, extra = 0;
        while (base > 0 && !InScale(scale, root, base)) { base--; extra++; }
        n = base;
        int step = d > 0 ? 1 : -1;
        for (int k = 0; k != d; k += step) {
            do { n += step; } while (n > 0 && n < 127 && !InScale(scale, root, n));
            if (n <= 0 || n >= 127) break;
        }
        n += extra;
    }
    return n < 0 ? 0 : n > 127 ? 127 : n;
}

#include <string>
// trk2als: el nombre de la nota escrito como en la escala (Sol menor: G A Bb
// C D Eb F; C3 = 60). Escala 0: sostenidos
std::string SpellPitch(int scale, int root, int pitch, bool withOct = true);

#endif
