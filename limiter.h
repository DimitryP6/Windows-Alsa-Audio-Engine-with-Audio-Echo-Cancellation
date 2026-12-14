#ifndef LIMITER_H
#define LIMITER_H


#include <cmath>


/**
 * This class represents a peak limiter, with an instant attack and a slow release.
 * Its envelope is never below the input, so the output never passes the threshold.
 * A howl tops out there instead of clipping in the DAC, so the reference stays what the speaker plays.
 * Kept in the header so that process() is inlined, since it runs once per sample.
 */
class Limiter {
  public:
    /**
     * Constructs a new instance of a Limiter class.
     * @param threshold is the highest the output can reach, in linear full scale.
     * @param release is how slowly the envelope falls back down (close to 1).
     */
    Limiter(float threshold, float release) : threshold(threshold), release(release) {}
    /**
     * Limits one sample.
     * @param sample is the input sample.
     * @return the limited sample.
     */
    float process(float sample) {
      // First, follow the peak: jump up to it right away, fall back slowly.
      const float magnitude = std::fabs(sample);
      this->envelope = (magnitude > this->envelope)
                       ? magnitude
                       : (this->release * this->envelope) + (1.0f - this->release) * magnitude;
      // Lastly, scale the sample down by however far the envelope is above the threshold.
      const float gain = (this->envelope > this->threshold) ? (this->threshold / this->envelope) : 1.0f;
      return sample * gain;
    }
    /**
     * Returns whether the limiter is currently reducing the output.
     * @return true if the envelope is above the threshold.
     */
    bool limiting() const { return this->envelope > this->threshold; }
  private:
    float threshold;
    float release;
    float envelope = 0.0f;
};


#endif // LIMITER_H
