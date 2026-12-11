#ifndef ENGINE_H
#define ENGINE_H

#include "agm_mixer.h"
#include "hw_mixer.h"

#include <agm/agm_api.h>
#include <tinyalsa/pcm.h>

#include <atomic>
#include <cstdint>
#include <vector>

// The gain module's gain is Q13: 1.0 is 1 << 13
constexpr unsigned int gain_q_bits = 13;

// What the app needs: main() sets the defaults, -h lists the options
struct engine_config {
    // The frontends' virtual card, the backends' physical card, and each
    // stream's frontend (virtual pcm) and backend (physical pcm) device
    unsigned int virtual_card, physical_card;
    unsigned int play_virtual_device, play_physical_device;
    unsigned int cap_virtual_device, cap_physical_device;
    // AGM's XML files: each virtual card's frontends, the backends' configs
    const char   *card_defs_xml, *backend_conf_xml;
    unsigned int rate;
    // Both streams run on the same period size and count
    unsigned int period_size;
    unsigned int period_count;
    unsigned int cap_channels, play_channels;
    pcm_format   cap_format, play_format;
    // The mixer_paths XML file and each stream's path in it; "" means none
    const char   *mixer_paths_xml;
    const char   *cap_mixer_path, *play_mixer_path;
    // The graph KVs of each stream's use case
    std::vector<agm_key_value> cap_graph_kvs, play_graph_kvs;
};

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

    // For the control thread: a new gain for the gain module, sent while the
    // graph runs
    bool set_dsp_gain(float gain);

    // A gain as the gain module takes it, in Q13
    static uint16_t gain_to_q13(float gain);

private:
    // Each app writes its own; run() calls it once per block
    virtual void render(const AudioContext &ctx) = 0;

    static bool describe_format(pcm_format format, unsigned int &bytes,
                                const char *&name);
    bool apply_mixer_paths(const engine_config &cfg);
    bool setup_graphs(const engine_config &cfg);
    pcm *open_stream(unsigned int card, unsigned int device,
                     unsigned int flags, pcm_config &config);

    void convert_to_float();
    void convert_to_raw();

    bool prime_playback();

    pcm *play_pcm = nullptr;
    pcm *cap_pcm  = nullptr;

    // Members, destroyed after ~AudioEngine() closes the PCMs, last one first:
    // agm_mixer disconnects the graphs, then hw_mixer restores the mixer
    HwMixer  hw_mixer;
    AgmMixer agm_mixer;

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

    bool ready = false;
};

#endif
