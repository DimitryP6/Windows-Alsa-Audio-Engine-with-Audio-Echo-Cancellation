#include "wav_io.h"
#include <sndfile.h>
#include <cstdio>


// libsndfile API: https://libsndfile.github.io/libsndfile/api.html
bool wav_read_mono(const char *path, unsigned int expected_rate, std::vector<float> &out) {
  // First, open the file. libsndfile fills info with its rate, channels and length.
  SF_INFO info = {};
  SNDFILE *file = sf_open(path, SFM_READ, &info);
  if (!file) {
    fprintf(stderr, "FAIL: cannot open %s: %s\n", path, sf_strerror(nullptr));
    return false;
  }
  // Second, check the rate, since there is no resampling.
  if (static_cast<unsigned int>(info.samplerate) != expected_rate) {
    fprintf(stderr, "FAIL: %s is %d Hz, the engine %u Hz (no resampling)\n",
            path, info.samplerate, expected_rate);
    sf_close(file);
    return false;
  }
  // Third, read every frame interleaved, as floats in [-1, 1] whatever the file's format.
  const unsigned int channels = static_cast<unsigned int>(info.channels);
  std::vector<float> interleaved(static_cast<size_t>(info.frames) * channels);
  const sf_count_t num_frames = sf_readf_float(file, interleaved.data(), info.frames);
  sf_close(file);
  // Lastly, average every channel into one, since the canceller works on mono.
  out.assign(static_cast<size_t>(num_frames), 0.0f);
  for (size_t frame_index = 0; frame_index < out.size(); frame_index++) {
    float sum = 0.0f;
    for (unsigned int channel_index = 0; channel_index < channels; channel_index++)
      sum += interleaved[frame_index * channels + channel_index];
    out[frame_index] = sum / channels;
  }
  printf("File: %s, %d Hz, %u channels -> mono, %.2f s\n", path, info.samplerate,
          channels, static_cast<double>(num_frames) / info.samplerate);
  return true;
}
bool wav_write_mono16(const char *path, const std::vector<float> &samples, unsigned int rate) {
  // First, describe the file to write: mono, 16-bit PCM WAV.
  SF_INFO info = {};
  info.samplerate = static_cast<int>(rate);
  info.channels = 1;
  info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
  SNDFILE *file = sf_open(path, SFM_WRITE, &info);
  if (!file) {
    fprintf(stderr, "FAIL: cannot write %s: %s\n", path, sf_strerror(nullptr));
    return false;
  }
  // Second, clip floats past +-1. Without this, they wrap around to the other sign.
  // https://libsndfile.github.io/libsndfile/command.html#sfc_set_clipping
  sf_command(file, SFC_SET_CLIPPING, nullptr, SF_TRUE);
  // Lastly, write every sample, and check that all of them made it.
  const sf_count_t written = sf_writef_float(file, samples.data(),
                                             static_cast<sf_count_t>(samples.size()));
  const bool ok = (sf_close(file) == 0) && (written == static_cast<sf_count_t>(samples.size()));
  printf("Wrote: %s, %.2f s\n", path, static_cast<double>(samples.size()) / rate);
  return ok;
}
