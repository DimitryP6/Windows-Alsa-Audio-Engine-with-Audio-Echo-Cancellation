#ifndef KARAOKE_ENGINE_H
#define KARAOKE_ENGINE_H


#include "engine.h"
#include "aec.h"
#include "limiter.h"
#include "freq_shifter.h"
#include <atomic>
#include <memory>
#include <vector>


/**
 * A mode represents what goes into the speaker, and can be a:
 * AEC : the file (open loop)
 * AFC : G * mic (closed loop which can howl)
 * KARAOKE : the file + G * mic (both in one filter)
 */
enum class Mode { AEC, AFC, KARAOKE };
/**
 * A KaraokeSettings represents the setting for the karaoke engine,
 * and contains the following.
 */
struct KaraokeSettings {
  Mode mode;
  const char *input_file; // the input file for AEC or KARAOKE mode.
  float filter_ms; // the length of the canceller coefficients: latency + room tail.
  float music_level; // gain on the file.
  float start_gain_db; // the loop gain.
};


class KaraokeEngine : public AudioEngine {
  public:
    /**
     * Instantiates a new KaraokeEngine. Explicit so that KaraokeSettings does not count.
     * @param settings are the settings for the KaraokeEngine.
     * @return a new instance of a KaraokeEngine.
     */
    explicit KaraokeEngine(const KaraokeSettings &settings)
                          : settings(settings), gain_db(settings.start_gain_db) {}
    /**
     * Sets up before configuration in the main thread.
     * @param cfg are the engine configurations.
     * @return whether setup was successful.
     */
    bool setup(const engine_config &cfg);
    /**
     * Records the last seconds of the microphone, cancelled output, and reference audio.
     * @param rate is the sampling rate for the output.
     * @return whether the saving succeeded.
     */
    bool save_recordings(unsigned int rate) const;
    /**
     * Returns the mode of this KaraokeEngine.
     * @return the mode.
     */
    Mode mode() const { return this->settings.mode; }
    //------------------------ CONTROLS ------------------------
    /**
     * Set the gain.
     * @param db is the gain in decibels.
     */
    void set_gain_db(float db) { this->gain_db = db; }
    /**
     * Gets the loop gain G.
     * @return the gain in decibels.
     */
    float get_gain_db() const { return this->gain_db.load(); }
    /**
     * Toggles mute: when muted, both the file and the mic loop are silenced.
     */
    void toggle_mute() { this->muted = !this->muted.load(); }
    /**
     * Checks whether the output is muted.
     * @return true if muted.
     */
    bool is_muted() const { return this->muted.load(); }
    /**
     * Toggles whether the played-back mic signal is the canceller's output e
     * or the raw mic d. The filter keeps adapting either way.
     */
    void toggle_canceller() { this->canceller_in_loop = !this->canceller_in_loop.load(); }
    /**
     * Checks whether the canceller's output is in the loop.
     * @return true if e is played back, false if the raw mic d is.
     */
    bool canceller_on() const { return this->canceller_in_loop.load(); }
    /**
     * Toggles the frequency shift on the played-back mic signal.
     */
    void toggle_shift() { this->shift_on = !this->shift_on.load(); }
    /**
     * Checks whether the frequency shift is on.
     * @return true if the shift is applied.
     */
    bool shift_enabled() const { return this->shift_on.load(); }
    /**
     * Asks render() to zero the canceller's weights and history at the start
     * of its next period.
     */
    void request_reset() { this->reset_requested = true; }
    //------------------------ METRICS ------------------------
    /**
     * Gets the echo return loss enhancement, 10·log10(P_d / P_e), from the
     * smoothed mic and output powers.
     * @return the ERLE in decibels.
     */
    float erle_db() const { return this->erle.load(); }
    /**
     * Checks whether the mic is far enough above the noise floor for the
     * ERLE to mean anything.
     * @return true if the ERLE is valid.
     */
    bool erle_valid() const { return this->valid.load(); }
    /**
     * Gets the smoothed mic power.
     * @return the mic level in dBFS.
     */
    float mic_level_db() const { return this->mic_db.load(); }
    /**
     * Gets the power of the last period sent to the speaker.
     * @return the output level in dBFS.
     */
    float out_level_db() const { return this->out_db.load(); }
    /**
     * Checks whether the limiter was reducing the output at the end of the
     * last period, a sign the loop is close to howling.
     * @return true if the limiter is active.
     */
    bool limiting() const { return this->limiter_on.load(); }
    /**
     * Gets the average time render() has taken per period since the start.
     * @return the average render time in milliseconds.
     */
    float render_avg_ms() const { return this->avg_ms.load(); }
    /**
     * Gets the longest time render() has taken for one period. It must stay
     * below the period's duration (20 ms at 960 frames, 48 kHz).
     * @return the maximum render time in milliseconds.
     */
    float render_max_ms() const { return this->max_ms.load(); }
  private:
    void render(const AudioContext &ctx) override;
    void record(unsigned int frames);
    KaraokeSettings settings;
    std::vector<float> file;
    size_t file_pos = 0;
    std::unique_ptr<Aec> aec;
    std::unique_ptr<FreqShifter> shifter;
    Limiter limiter{0.5f, 0.9995f};
    // Periods.
    std::vector<float> mic_period, ref_period, err_period, out_period;
    // Ring of the last recorded seconds.
    std::vector<float> rec_desired, rec_error, rec_ref;
    size_t rec_pos = 0;
    bool rec_wrapped = false;
    // Render timing on the audio thread.
    double total_ms = 0.0;
    unsigned long periods = 0;
    // Controls and metrics.
    std::atomic<float> gain_db;
    std::atomic<bool> muted = false;
    std::atomic<bool> canceller_in_loop = true;
    std::atomic<bool> shift_on = false;
    std::atomic<bool> reset_requested = false;
    std::atomic<float> erle = 0.0f;
    std::atomic<bool> valid = false;
    std::atomic<float> mic_db = -120.0f;
    std::atomic<float> out_db = -120.0f;
    std::atomic<bool> limiter_on = false;
    std::atomic<float> avg_ms = 0.0f;
    std::atomic<float> max_ms = 0.0f;
};


#endif // KARAOKE_ENGINE_H