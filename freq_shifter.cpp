#include "freq_shifter.h"
#include <cmath>


constexpr double pi = 3.14159265358979323846;


FreqShifter::FreqShifter(float shift_hz, unsigned int rate, unsigned int taps)
                        : num_taps(taps | 1u), half(num_taps / 2), hilbert(num_taps, 0.0f),
                          hist(2 * num_taps, 0.0f), phase_step(2.0 * pi * shift_hz / rate) {
  // The ideal Hilbert taps are 2 / (pi * m) at odd m, and 0 at even m, where m counts from the center.
  // A Hamming window tapers them, so that cutting the filter off does not ripple.
  for (unsigned int tap_index = 0; tap_index < this->num_taps; tap_index++) {
    const int m = static_cast<int>(tap_index) - static_cast<int>(this->half);
    if (m % 2 != 0) {
      const double window = 0.54 - 0.46 * std::cos(2.0 * pi * tap_index / (this->num_taps - 1));
      this->hilbert[tap_index] = static_cast<float>(2.0 / (pi * m) * window);
    }
  }
}
float FreqShifter::process(float sample) {
  // First, push the newest sample into hist[pos...pos+num_taps-1], the same ring buffer as Aec.
  this->pos = (this->pos == 0) ? (this->num_taps - 1) : (this->pos - 1);
  this->hist[this->pos] = sample;
  this->hist[this->pos + this->num_taps] = sample;
  const float *x = this->hist.data() + this->pos;
  // Second, the imaginary part: the Hilbert filter over the window.
  float imag = 0.0f;
  for (unsigned int past_index = 0; past_index < this->num_taps; past_index++) {
    imag += this->hilbert[past_index] * x[past_index];
  }
  // Third, the real part: the input delayed to the filter's center, so both line up.
  const float real = x[this->half];
  // Fourth, rotate by the phase, which moves every frequency up by shift_hz.
  const float out = real * static_cast<float>(std::cos(this->phase))
                  - imag * static_cast<float>(std::sin(this->phase));
  // Lastly, advance the phase, wrapped to keep it precise.
  this->phase += this->phase_step;
  if (this->phase > 2.0 * pi)
    this->phase -= 2.0 * pi;
  return out;
}
