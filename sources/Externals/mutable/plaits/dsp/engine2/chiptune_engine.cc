// Copyright 2021 Emilie Gillet.
//
// Author: Emilie Gillet (emilie.o.gillet@gmail.com)
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
// 
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
// 
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.
// 
// See http://creativecommons.org/licenses/MIT/ for more information.
//
// -----------------------------------------------------------------------------
//
// Chiptune waveforms with arpeggiator.

#include "plaits/dsp/engine2/chiptune_engine.h"

#include <algorithm>
#include <cmath>

namespace plaits {

using namespace std;
using namespace stmlib;

void ChiptuneEngine::Init(BufferAllocator* allocator) {
  bass_.Init();
  for (int i = 0; i < 2; ++i) { pulse_[i].Init(); tri_[i].Init(); }
  for (int i = 0; i < kChordNumNotes; ++i) {
    voice_[i].Init();
  }
  
  chords_.Init(allocator);
  
  arpeggiator_.Init();
  
  arpeggiator_pattern_selector_.Init(12, 0.075f, false);
  
  envelope_shape_ = NO_ENVELOPE;
  crush_count_ = 0;
  crush_held_ = 0.0f;
  envelope_state_ = 0.0f;
  aux_envelope_amount_ = 0.0f;
}

void ChiptuneEngine::Reset() {
  chords_.Reset();
}

void ChiptuneEngine::Render(
    const EngineParameters& parameters,
    float* out,
    float* aux,
    size_t size,
    bool* already_enveloped) {
  const float f0 = NoteToFrequency(parameters.note);
  const float shape = parameters.morph * 0.995f;
  const bool clocked = !(parameters.trigger & TRIGGER_UNPATCHED);
  float root_transposition = 1.0f;
  
  *already_enveloped = clocked;
  
  // trk2als (Chancho): sin acordes ni arpegio. Dos voces cuadradas
  // desafinadas entre sí (HARMONICS: 0 a 50 cents), la forma con MORPH y el
  // "crujido" de las consolas viejas con TIMBRE (menos resolución y menos
  // muestras: de limpio a 8 bits)
  (void)clocked ;
  if (parameters.trigger & TRIGGER_RISING_EDGE) envelope_state_ = 1.0f;
  const float detune = SemitonesToRatio(parameters.harmonics * 0.5f);
  // FORMA en cuatro escalones, como el NES: pulso 12.5 %, 25 %, cuadrado y
  // triángulo (el de 4 bits)
  int zone = int(shape * 4.0f);
  if (zone > 3) zone = 3;
  static const float duty[3] = { 0.125f, 0.25f, 0.5f };
  if (zone < 3) {
    pulse_[0].Render(f0, duty[zone], 1.0f, out, size);
    pulse_[1].Render(f0 * detune, duty[zone], 1.0f, aux, size);
  } else {
    tri_[0].Render(f0, out, size);
    tri_[1].Render(f0 * detune, aux, size);
  }
  const float crush = parameters.timbre;
  const int hold = 1 + int(crush * crush * 15.0f);
  const float levels = crush < 0.02f ? 0.0f : SemitonesToRatio((1.0f - crush) * 96.0f) * 4.0f;
  for (size_t i = 0; i < size; ++i) {
    float s = parameters.harmonics > 0.0f ? (out[i] + aux[i]) * 0.5f : out[i];
    if (levels > 0.0f) s = floorf(s * levels + 0.5f) / levels;
    if (++crush_count_ >= hold) { crush_count_ = 0; crush_held_ = s; }
    out[i] = hold > 1 ? crush_held_ : s;
  }

  // Render bass note.
  bass_.Render(f0 * 0.5f * root_transposition, aux, size);
  
  // Apply envelope if necessary.
  if (envelope_shape_ != NO_ENVELOPE) {
    const float shape = fabsf(envelope_shape_);
    const float decay = 1.0f - \
        2.0f / kSampleRate * SemitonesToRatio(60.0f * shape) * shape;
    float aux_envelope_amount = envelope_shape_ * 20.0f;
    CONSTRAIN(aux_envelope_amount, 0.0f, 1.0f);
    
    for (size_t i = 0; i < size; ++i) {
      ONE_POLE(aux_envelope_amount_, aux_envelope_amount, 0.01f);
      envelope_state_ *= decay;
      out[i] *= envelope_state_;
      aux[i] *= 1.0f + aux_envelope_amount_ * (envelope_state_ - 1.0f);
    }
  }
}

}  // namespace plaits
