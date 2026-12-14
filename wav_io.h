#ifndef WAV_IO_H
#define WAV_IO_H


#include <vector>


/**
 * Reads an audio file, mixed down to mono floats in [-1, 1]. Any format libsndfile knows works.
 * There is no resampling, so the file must already run at the engine's rate.
 * @param path is the path to the audio file.
 * @param expected_rate is the engine's sample rate.
 * @param out is where the mono samples are written to.
 * @return whether the file was read successfully.
 */
bool wav_read_mono(const char *path, unsigned int expected_rate, std::vector<float> &out);
/**
 * Writes mono floats as a 16-bit PCM WAV, clipped at full scale.
 * @param path is the path of the WAV file to write.
 * @param samples are the mono samples, in [-1, 1].
 * @param rate is the sample rate of the samples.
 * @return whether the file was written successfully.
 */
bool wav_write_mono16(const char *path, const std::vector<float> &samples, unsigned int rate);


#endif // WAV_IO_H
