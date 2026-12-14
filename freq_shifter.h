#ifndef FREQ_SHIFTER_H
#define FREQ_SHIFTER_H


#include <vector>


/**
 * This class represents a single-sideband frequency shifter, where every frequency moves up by shift_hz.
 * out = Re{(x + j * H{x}) * e^(j * w * n)} = x * cos(w * n) - H{x} * sin(w * n)
 * H is a windowed FIR Hilbert transformer, and the real path is delayed by half its length to line up.
 * A few Hz is inaudible on speech and snaps, and it breaks the correlation between the mic and the
 * reference that biases feedback cancellation (Hellgren & Forssell 2001).
 */
class FreqShifter {
  public:
    /**
     * Constructs a new instance of a FreqShifter class.
     * @param shift_hz is how far every frequency moves up, in Hz.
     * @param rate is the sample rate.
     * @param taps is the length of the Hilbert filter, made odd so that it has a center.
     */
    FreqShifter(float shift_hz, unsigned int rate, unsigned int taps = 255);
    /**
     * Shifts one sample.
     * @param sample is the input sample.
     * @return the shifted sample.
     */
    float process(float sample);
  private:
    unsigned int num_taps;
    unsigned int half; // the center tap, which is also the real path's delay.
    std::vector<float> hilbert; // the Hilbert filter's coefficients.
    std::vector<float> hist; // represents a ring buffer, of size 2 * num_taps.
    unsigned int pos = 0; // position in the ring buffer.
    double phase_step; // how far the phase moves per sample, in radians.
    double phase = 0.0;
};


#endif // FREQ_SHIFTER_H
