#include "karaoke_engine.h"
#include "wav_io.h"
#include <chrono>
#include <cmath>
#include <cstdio>


// Values for the canceller.
constexpr float aec_mu = 0.5f;
constexpr float aec_eps = 0.05f;
constexpr double aec_ema_alpha = 0.9998;
constexpr double aec_noise_power = 1e-7;
// The decorrelating frequency shift.
constexpr float shift_hz = 5.0f;
// How many seconds to keep in recording.
constexpr unsigned int record_seconds = 30;


bool KaraokeEngine::setup(const engine_config &cfg) {
  if (this->settings.mode != Mode::AFC) {
    if (!wav_read_mono(this->settings.input_file, cfg.rate, this->file))
      return false;
    if (this->file.empty()) {
      fprintf(stderr, "FAIL: %s has no samples\n", this->settings.input_file);
      return false;
    }
  }
  const unsigned int taps = static_cast<unsigned int>(this->settings.filter_ms * cfg.rate / 1000.0f);
  this->aec = std::make_unique<Aec>(taps, aec_mu, aec_eps, aec_ema_alpha, aec_noise_power);
  shifter = std::make_unique<FreqShifter>(shift_hz, cfg.rate);
  this->mic_period.assign(cfg.period_size, 0.0f);
  this->ref_period.assign(cfg.period_size, 0.0f);
  this->err_period.assign(cfg.period_size, 0.0f);
  this->out_period.assign(cfg.period_size, 0.0f);
  const size_t rec_capacity = static_cast<size_t>(record_seconds) * cfg.rate;
  this->rec_desired.assign(rec_capacity, 0.0f);
  this->rec_error.assign(rec_capacity, 0.0f);
  this->rec_ref.assign(rec_capacity, 0.0f);
  printf("Canceller: %u taps -> %.0f ms, mu %.2f, eps %.3f\n", taps,
          this->settings.filter_ms, aec_mu, aec_eps);
  return true;
}
void KaraokeEngine::render(const AudioContext &ctx) {
  const auto start_time = std::chrono::steady_clock::now();
  const unsigned int frames = ctx.block_size;
  // Check if a reset was requested. If so, act on it.
  if (this->reset_requested.exchange(false))
    this->aec->reset();
  // Read the controls.
  const bool mute = this->muted.load();
  const float gain = mute ? 0.0f : std::pow(10.0f, this->gain_db.load() / 20.0f);
  const float music_level = mute ? 0.0f : this->settings.music_level;
  const bool cancel = this->canceller_in_loop.load();
  const bool shift = this->shift_on.load();
  const bool play_music = this->settings.mode != Mode::AFC;
  const bool play_mic = this->settings.mode != Mode::AEC;
  // Read the mic in.
  for (unsigned int mic_index = 0; mic_index < frames; mic_index++) 
    this->mic_period[mic_index] = ctx.block_in[mic_index * ctx.in_channels];
  // Get the error for this period, using the reference (last period).
  this->aec->process(this->mic_period.data(), this->ref_period.data(), this->err_period.data(), frames);
  // Adjust this period's output, by modifying the received error.
  double out_energy = 0.0;
  for (unsigned int out_index = 0; out_index < frames; out_index ++) {
    float mod_out = 0.0f;
    // Bring back the music if it is set to play.
    if (play_music) {
      mod_out += music_level * this->file[this->file_pos];
      if (++this->file_pos == this->file.size())
        this->file_pos = 0;
    }
    // Add in the mic if it is set to play.
    if (play_mic) {
      float mic_samples = cancel ? this->err_period[out_index] : this->mic_period[out_index];
      if (shift)
        mic_samples = this->shifter->process(mic_samples);
      mod_out += gain * mic_samples;
    }
    mod_out = this->limiter.process(mod_out);
    this->out_period[out_index] = mod_out;
    out_energy += static_cast<double>(mod_out) * mod_out;
    // Write the output.
    for (unsigned int channel_index = 0; channel_index < ctx.out_channels; channel_index++)
      ctx.block_out[out_index * ctx.out_channels + channel_index] = mod_out;
  }
  // Record the frames.
  record(frames);
  // This output is the next period's reference.
  this->ref_period.swap(this->out_period);
  // Update the meters.
  this->erle.store(static_cast<float>(aec->erle_db()));
  this->valid.store(aec->erle_valid());
  this->mic_db.store(static_cast<float>(10.0 * std::log10(this->aec->mic_power() + 1e-20)));
  this->out_db.store(static_cast<float>(10.0 * std::log10(out_energy / frames + 1e-20)));
  this->limiter_on.store(this->limiter.limiting());
  // Time.
  const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - start_time).count();
  this->total_ms += ms;
  this->periods++;
  this->avg_ms.store(static_cast<float>(this->total_ms / this->periods));
  if (ms > this->max_ms.load())
        this->max_ms.store(static_cast<float>(ms));
}
void KaraokeEngine::record(unsigned int frames) {
  for (unsigned int frame_index = 0; frame_index < frames; frame_index++) {
    this->rec_desired[this->rec_pos] = this->mic_period[frame_index];
    this->rec_error[this->rec_pos] = this->err_period[frame_index];
    this->rec_ref[this->rec_pos] = this->ref_period[frame_index];
    if (++this->rec_pos == this->rec_desired.size()) {
      this->rec_pos = 0;
      this->rec_wrapped = true;
    }
  }
}
static std::vector<float> unwrap(const std::vector<float> &ring, size_t pos, bool wrapped) {
  if (!wrapped)
    return std::vector<float>(ring.begin(), ring.begin() + pos);
  std::vector<float> out(ring.begin() + pos, ring.end());
  out.insert(out.end(), ring.begin(), ring.begin() + pos);
  return out;
}
bool KaraokeEngine::save_recordings(unsigned int rate) const {
  const bool ok_desired = wav_write_mono16("mic.wav", unwrap(this->rec_desired, this->rec_pos, this->rec_wrapped), rate);
  const bool ok_error = wav_write_mono16("aec_out.wav", unwrap(this->rec_error, this->rec_pos, this->rec_wrapped), rate);
  const bool ok_ref = wav_write_mono16("ref.wav", unwrap(this->rec_ref, this->rec_pos, this->rec_wrapped), rate);
  return (ok_desired && ok_error && ok_ref);
}