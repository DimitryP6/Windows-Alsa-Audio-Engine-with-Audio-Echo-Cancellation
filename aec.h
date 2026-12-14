#ifndef AEC_H
#define AEC_H


/**
 * This class represents a time-domain NLMS canceller, with one update per sample.
 * The filter contains the whole echo path (latency + room tail).
 * The convention for coefficients is that c[k] multiplies the reference sample from k samples ago,
 * so c[0] is the newest.
 */
class Aec {
  public:
    /**
     * Constructs a new instance of an Aec class.
     * @param filter_len is the number of taps.
     * @param mu is the NLMS algorithm step size.
     * @param eps is a reference energy added to keep silence from blowing up.
     * @param ema_alpha is the smoothing coefficient for ERLE metric (close to 1).
     * @param noise_power is the microphone noise floor. ERLE valid if only above it.
     */
    Aec(unsigned int filter_len, float mu, float eps, double ema_alpha, double noise_power);
    /**
     * Cancels out one period, where ref[n] is the sample sent to the speaker when mic[n] arrived.
     * @param mic are the mic samples (desired).
     * @param ref are the speaker reference samples (x).
     * @param out is the echo-cancelled output (error).
     * @param num_frames is the numbers of frames in this period.
     */
    void process(const float *mic, const float *ref, const float *out, unsigned int num_frames);
    /**
     * Returns the ERLE metric in decibels.
     */
    double erle_db() const;
    /**
     * Returns whether the ERLE metric is valid (above the noise_power).
     */
    bool erle_valid() const;
    /**
     * Returns the microphone power.
     * @return the power of the microphone, in DB.
     */
    double mic_power() const { return this->power_mic; }
    /**
     * Resets the values for this audio echo canceller.
     */
    void reset();
    /**
     * Returns a pointer to the coefficients of this audio echo canceller.
     * @return a pointer to the coefficients.
     */
    const float *coefficients() const { return this->coeff; }
    /**
     * Returns the length of the coefficient vector.
     * @return the length of the coefficient vector.
     */
    unsigned int length() const { return this->len; }
    ~Aec();
    /**
     * Prohibits the copying by construction or assignment, as this class owns pointers.
     */
    Aec(const Aec &) = delete;
    Aec &operator=(const Aec &) = delete;
  private:
    unsigned int len;
    float mu;
    float eps;
    double ema_alpha;
    double noise_power;
    float *coeff = nullptr;
    float *hist = nullptr; // represents a ring buffer, of size 2 * len.
    unsigned int pos = 0; // position in the ring buffer.
    double ref_energy = 0.0; // running square of samples.
    double power_mic = 0.0;
    double power_error = 0.0;
}


#endif // AEC_H