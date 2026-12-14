#include "aec.h"
#include <cmath>
#include <cstring>


Aec::Aec(unsigned int filter_len, float mu, float eps, double ema_alpha, double noise_power)
        : len(filter_len), mu(mu), eps(eps), ema_alpha(ema_alpha), noise_power(noise_power) {
  this->coeff = new float[this->len]();
  this->hist = new float[2*this->len]();
}
Aec::~Aec() {
  delete[] this->hist;
  delete[] this->coeff;
}
void Aec::reset() {
  std::memset(this->coeff, 0, sizeof(float) * this->len);
  std::memset(this->hist, 0, sizeof(float) * 2 * this->len);
  this->pos = 0;
  this->ref_energy = 0.0;
  this->power_mic = 0.0;
  this->power_error = 0.0;
}
double Aec::erle_db() const {
  return (10.0 * std::log10((this->power_mic + 1e-20) / (power_error + 1e-20)));
}
bool Aec::erle_valid() const {
  return (this->power_mic > 10.0 * noise_power);
}
void Aec::process(const float *mic, const float *ref, float *out, unsigned int num_frames) {
  for (unsigned int sample_i = 0; sample_i < num_frames; sample_i++) {
    // First, push the newest sample into hist[pos...pos+len-1]. That is, in reverse order.
    // Shift pos as if in a ring buffer.
    this->pos = (this->pos == 0) ? (this->len - 1) : (this->pos - 1);
    const float leaving_sample = this->hist[this->pos];
    const float arriving_sample = ref[sample_i];
    this->hist[this->pos] = arriving_sample;
    this->hist[this->pos + this->len] = arriving_sample;
    // Second, update the running x*x.
    this->ref_energy += (static_cast<double>(arriving_sample) * arriving_sample)
                      - (static_cast<double>(leaving_sample) * leaving_sample);
    if (this->ref_energy < 0.0)
      this->ref_energy = 0.0;
    // Third, get the reference start from some amount of samples ago.
    const float *x = this->hist + this->pos;
    // Fourth, echo estimate with y = w dot x, and error = desired - y.
    float y = 0.0f;
    for (unsigned int past_index = 0; past_index < this->len; past_index++) {
      y += this->coeff[past_index] * x[past_index];
    }
    const float desired = mic[sample_i];
    const float error = desired - y;
    out[sample_i] = error;
    // Fifth, update with NLMS.
    const float mult = (this->mu * error) / (static_cast<float>(ref_energy) + this->eps);
    for (unsigned int past_index = 0; past_index < this->len; past_index++) {
      this->coeff[past_index] += mult * x[past_index];
    }
    // Lastly, adjust the metrics, using an exponential moving average of desired^2 and error^2.
    this->power_mic = (this->ema_alpha * this->power_mic) 
                      + (1.0 - this->ema_alpha) * static_cast<double>(desired) * desired;
    this->power_error = (this->ema_alpha * this->power_error) 
                      + (1.0 - this->ema_alpha) * static_cast<double>(error) * error;
  }
}