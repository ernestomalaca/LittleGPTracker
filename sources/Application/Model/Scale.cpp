// trk2als: escalas de Ableton Live (ver Scale.h)
#include "Scale.h"
#include <stdio.h>

const char *scaleNotes[scaleNoteCount] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};

const char *scaleNames[scaleCount] = {
    "Off",
    "Major",
    "Minor",
    "Dorian",
    "Mixolydian",
    "Lydian",
    "Phrygian",
    "Locrian",
    "Whole Tone",
    "Half-whole Dim.",
    "Whole-half Dim.",
    "Minor Blues",
    "Minor Pentatonic",
    "Major Pentatonic",
    "Harmonic Minor",
    "Harmonic Major",
    "Dorian #4",
    "Phrygian Dominant",
    "Melodic Minor",
    "Lydian Augmented",
    "Lydian Dominant",
    "Super Locrian",
    "8-Tone Spanish",
    "Bhairav",
    "Hungarian Minor",
    "Hirajoshi",
    "In-Sen",
    "Iwato",
    "Kumoi",
    "Pelog Selisir",
    "Pelog Tembung",
    "Messiaen 3",
    "Messiaen 4",
    "Messiaen 5",
    "Messiaen 6",
    "Messiaen 7",
};

const bool scaleSteps[scaleCount][scaleNoteCount] = {
    {1,1,1,1,1,1,1,1,1,1,1,1}, // Off
    {1,0,1,0,1,1,0,1,0,1,0,1}, // Major
    {1,0,1,1,0,1,0,1,1,0,1,0}, // Minor
    {1,0,1,1,0,1,0,1,0,1,1,0}, // Dorian
    {1,0,1,0,1,1,0,1,0,1,1,0}, // Mixolydian
    {1,0,1,0,1,0,1,1,0,1,0,1}, // Lydian
    {1,1,0,1,0,1,0,1,1,0,1,0}, // Phrygian
    {1,1,0,1,0,1,1,0,1,0,1,0}, // Locrian
    {1,0,1,0,1,0,1,0,1,0,1,0}, // Whole Tone
    {1,1,0,1,1,0,1,1,0,1,1,0}, // Half-whole Dim.
    {1,0,1,1,0,1,1,0,1,1,0,1}, // Whole-half Dim.
    {1,0,0,1,0,1,1,1,0,0,1,0}, // Minor Blues
    {1,0,0,1,0,1,0,1,0,0,1,0}, // Minor Pentatonic
    {1,0,1,0,1,0,0,1,0,1,0,0}, // Major Pentatonic
    {1,0,1,1,0,1,0,1,1,0,0,1}, // Harmonic Minor
    {1,0,1,0,1,1,0,1,1,0,0,1}, // Harmonic Major
    {1,0,1,1,0,0,1,1,0,1,1,0}, // Dorian #4
    {1,1,0,0,1,1,0,1,1,0,1,0}, // Phrygian Dominant
    {1,0,1,1,0,1,0,1,0,1,0,1}, // Melodic Minor
    {1,0,1,0,1,0,1,0,1,1,0,1}, // Lydian Augmented
    {1,0,1,0,1,0,1,1,0,1,1,0}, // Lydian Dominant
    {1,1,0,1,1,0,1,0,1,0,1,0}, // Super Locrian
    {1,1,0,1,1,1,1,0,1,0,1,0}, // 8-Tone Spanish
    {1,1,0,0,1,1,0,1,1,0,0,1}, // Bhairav
    {1,0,1,1,0,0,1,1,1,0,0,1}, // Hungarian Minor
    {1,0,1,1,0,0,0,1,1,0,0,0}, // Hirajoshi
    {1,1,0,0,0,1,0,1,0,0,1,0}, // In-Sen
    {1,1,0,0,0,1,1,0,0,0,1,0}, // Iwato
    {1,0,1,1,0,0,0,1,0,1,0,0}, // Kumoi
    {1,1,0,1,0,0,0,1,1,0,0,0}, // Pelog Selisir
    {1,1,0,0,0,1,0,1,1,0,0,0}, // Pelog Tembung
    {1,0,1,1,1,0,1,1,1,0,1,1}, // Messiaen 3
    {1,1,1,0,0,1,1,1,1,0,0,1}, // Messiaen 4
    {1,1,0,0,0,1,1,1,0,0,0,1}, // Messiaen 5
    {1,0,1,0,1,1,1,0,1,0,1,1}, // Messiaen 6
    {1,1,1,1,0,1,1,1,1,1,0,1}, // Messiaen 7
};

// trk2als: // nombre de la nota escrito como en la escala (Do menor: C D Eb F G Ab Bb):
// en las escalas de 7 notas cada grado usa su propia letra; en las demás,
// bemoles o sostenidos según la tonalidad
static const int natPc[7] = {0, 2, 4, 5, 7, 9, 11};   // C D E F G A B
static const char letters[8] = "CDEFGAB";

static int spell7(int scale, int root, int rootLetter, int *letterOf, int *accOf) {
    int deg = 0, cost = 0;
    for (int i = 0; i < 12; i++) {
        if (!scaleSteps[scale][i]) continue;
        int pc = (root + i) % 12;
        int l = (rootLetter + deg) % 7;
        int acc = ((pc - natPc[l]) % 12 + 12) % 12;
        if (acc > 6) acc -= 12;
        if (acc < -2 || acc > 2) return 1000;
        letterOf[pc] = l;
        accOf[pc] = acc;
        cost += acc < 0 ? -acc : acc;
        deg++;
    }
    return cost;
}

std::string SpellPitch(int scale, int root, int pitch, bool withOct) {
    static const char *sharps[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    static const char *flats[12] = {"C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B"};
    root = ((root % 12) + 12) % 12;
    if (pitch < 0) return "-";
    int pc = pitch % 12, oct = pitch / 12 - 2;
    char buf[12];
    if (scale <= 0 || scale >= scaleCount) {
        if (withOct) sprintf(buf, "%s%d", sharps[pc], oct); else sprintf(buf, "%s", sharps[pc]);
        return buf;
    }
    int count = 0;
    for (int i = 0; i < 12; i++) count += scaleSteps[scale][i] ? 1 : 0;
    // la letra de la raíz: natural, o la de sostenido / bemol que dé menos alteraciones
    int sharpL = -1, flatL = -1;
    for (int l = 0; l < 7; l++) {
        if (natPc[l] == root) sharpL = flatL = l;
        if ((natPc[l] + 1) % 12 == root && sharpL < 0) sharpL = l;
        if ((natPc[l] + 11) % 12 == root && flatL < 0) flatL = l;
    }
    bool useFlats = false;
    if (count == 7) {
        int lA[12], aA[12], lB[12], aB[12];
        int cA = spell7(scale, root, sharpL, lA, aA);
        int cB = spell7(scale, root, flatL, lB, aB);
        int *letterOf = (cB <= cA) ? lB : lA, *accOf = (cB <= cA) ? aB : aA;
        int best = (cB <= cA) ? cB : cA;
        if (best < 1000) {
            int negative = 0;
            for (int i = 0; i < 12; i++)
                if (scaleSteps[scale][i] && accOf[(root + i) % 12] < 0) negative++;
            useFlats = negative > 0;
            if (scaleSteps[scale][(pc - root + 12) % 12]) {
                int l = letterOf[pc], acc = accOf[pc];
                if (l == 6 && pc == 0) oct--;    // B# es del Do de arriba
                if (l == 0 && pc == 11) oct++;   // Cb es del Si de abajo
                std::string n(1, letters[l]);
                if (acc > 0) n += std::string(acc, '#');
                if (acc < 0) n += std::string(-acc, 'b');
                if (withOct) sprintf(buf, "%s%d", n.c_str(), oct); else sprintf(buf, "%s", n.c_str());
                return buf;
            }
        }
    } else {
        // tonalidades menores (tercera menor) y raíces en tecla negra: bemoles
        useFlats = (scaleSteps[scale][3] && !scaleSteps[scale][4]) ||
                   (sharpL != flatL && root != 6);
    }
    if (withOct) sprintf(buf, "%s%d", useFlats ? flats[pc] : sharps[pc], oct); else sprintf(buf, "%s", useFlats ? flats[pc] : sharps[pc]);
    return buf;
}

