#ifndef ENGINE_H
#define ENGINE_H


#include "audio_backend.h"
#include <atomic>


// The part every app shares; a derived class writes render()
class AudioEngine {
public:
    struct AudioContext {
        unsigned rate, in_channels, out_channels, block_size;
        const float* block_in;
        float*       block_out;
    };

    // Virtual: deleting through an AudioEngine pointer runs the derived one too
    virtual ~AudioEngine();

    void configure(const engine_config &cfg);

    bool is_ready() { return ready; }

    bool run();

    void stop() { running = false; }

    /**
     * Returns the amount of xrusn that the audio engine has hit.
     * @return the count of xruns.
     */
    unsigned int xruns() const { return this->xrun_count.load(); }

private:
    // Each app writes its own; run() calls it once per block
    virtual void render(const AudioContext &ctx) = 0;

    static bool describe_format(pcm_format format, unsigned int &bytes,
                                const char *&name);
    void convert_to_float();
    void convert_to_raw();

    AudioBackend *backend = nullptr;
    engine_config cfg = {};

    unsigned char *cap_block_raw  = nullptr;
    unsigned char *play_block_raw = nullptr;

    float *cap_block_float  = nullptr;
    float *play_block_float = nullptr;

    AudioContext ctx = {};

    unsigned int threshold_frames                = 0;
    unsigned int cap_bytes_per_sample            = 0;
    unsigned int play_bytes_per_sample           = 0;
    unsigned int cap_bytes_per_sample_container  = 0;
    unsigned int play_bytes_per_sample_container = 0;
    unsigned int cap_samples_per_block           = 0;
    unsigned int play_samples_per_block          = 0;
    double       cap_scale                       = 0.0;
    double       play_scale                      = 0.0;

    // stop() is called from other threads: atomic
    std::atomic<bool> running = true;
    std::atomic<unsigned int> xrun_count = 0;

    bool ready = false;
};

#endif
