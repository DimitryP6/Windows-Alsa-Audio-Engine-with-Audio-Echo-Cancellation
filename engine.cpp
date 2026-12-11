#include "engine.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

void AudioEngine::configure(const engine_config &cfg)
{
    // Bytes per sample and a printable name, per stream
    const char *cap_format_name  = nullptr;
    const char *play_format_name = nullptr;

    if (!describe_format(cfg.cap_format, cap_bytes_per_sample,
                         cap_format_name)) {
        fprintf(stderr, "FAIL: unsupported capture format\n");
        return;
    }

    if (!describe_format(cfg.play_format, play_bytes_per_sample,
                         play_format_name)) {
        fprintf(stderr, "FAIL: unsupported playback format\n");
        return;
    }

    // Bytes a sample takes in the buffer (S24_LE: 3 used, 4 stored)
    cap_bytes_per_sample_container  = pcm_format_to_bits(cfg.cap_format) / 8;
    play_bytes_per_sample_container = pcm_format_to_bits(cfg.play_format) / 8;

    // One block per period, and the full-scale values for the int <-> float
    // conversion
    cap_samples_per_block  = cfg.period_size * cfg.cap_channels;
    play_samples_per_block = cfg.period_size * cfg.play_channels;

    const unsigned int cap_bytes_per_block  =
        cap_samples_per_block * cap_bytes_per_sample_container;
    const unsigned int play_bytes_per_block =
        play_samples_per_block * play_bytes_per_sample_container;

    cap_scale  = (1LL << (cap_bytes_per_sample * 8 - 1)) - 1;
    play_scale = (1LL << (play_bytes_per_sample * 8 - 1)) - 1;

    // The raw and float blocks of each stream, and what render() gets to see
    cap_block_raw    = new unsigned char[cap_bytes_per_block]();
    play_block_raw   = new unsigned char[play_bytes_per_block]();
    cap_block_float  = new float[cap_samples_per_block]();
    play_block_float = new float[play_samples_per_block]();

    ctx.rate         = cfg.rate;
    ctx.in_channels  = cfg.cap_channels;
    ctx.out_channels = cfg.play_channels;
    ctx.block_size   = cfg.period_size;
    ctx.block_in     = cap_block_float;
    ctx.block_out    = play_block_float;

    printf("sample rate  : %6u Hz \n", cfg.rate);
    printf("period       : %6u frames -> %.2f ms\n",
           cfg.period_size, 1000.0 * cfg.period_size / cfg.rate);
    printf("rings        : %6u frames x %u -> %.2f ms, each stream\n",
           cfg.period_size, cfg.period_count,
           1000.0 * cfg.period_size * cfg.period_count / cfg.rate);
    printf("channels     : capture %u, playback %u\n",
           cfg.cap_channels, cfg.play_channels);
    printf("format       : capture %s, playback %s\n",
           cap_format_name, play_format_name);

    // Paths first: the PCMs cannot start until the codec is routed
    if (!apply_mixer_paths(cfg))
        return;

    // Then the graphs: a frontend opens only once its graph is set up
    if (!setup_graphs(cfg))
        return;

    // Capture first: the priming comes from its granted period
    pcm_config cap_config = {};
    cap_config.channels        = cfg.cap_channels;
    cap_config.rate            = cfg.rate;
    cap_config.period_size     = cfg.period_size;
    cap_config.period_count    = cfg.period_count;
    cap_config.format          = cfg.cap_format;
    cap_config.start_threshold = 1;

    cap_pcm = open_stream(cfg.virtual_card, cfg.cap_virtual_device, PCM_IN,
                          cap_config);
    if (!cap_pcm)
        return;

    // Playback starts primed with a capture period plus a block, and the ring
    // has room for more: each write finds room at once, and the loop waits
    // only in the capture read
    threshold_frames = cap_config.period_size + cfg.period_size;

    const unsigned int cap_ring =
        cap_config.period_size * cap_config.period_count;

    // Playback starts by itself once the priming reaches start_threshold
    pcm_config play_config = {};
    play_config.channels        = cfg.play_channels;
    play_config.rate            = cfg.rate;
    play_config.period_size     = cfg.period_size;
    play_config.period_count    = cfg.period_count;
    play_config.format          = cfg.play_format;
    play_config.start_threshold = threshold_frames;

    play_pcm = open_stream(cfg.virtual_card, cfg.play_virtual_device,
                           PCM_OUT, play_config);
    if (!play_pcm)
        return;

    const unsigned int play_ring =
        play_config.period_size * play_config.period_count;

    printf("priming      : %6u frames -> %.2f ms\n\n",
           threshold_frames, 1000.0 * threshold_frames / cfg.rate);

    // Priming must fit in the playback ring
    if (threshold_frames > play_ring) {
        fprintf(stderr, "FAIL: priming (%u frames) exceeds the playback ring "
                        "(%u frames)\n", threshold_frames, play_ring);
        return;
    }

    if (threshold_frames > cap_ring)
        fprintf(stderr, "NOTE: priming (%u frames) is deeper than the capture "
                        "ring (%u frames)\n\n", threshold_frames, cap_ring);

    ready = true;
}

// For the control thread, never the audio thread: setParam waits for the DSP
// to answer. AGM takes the playback session's lock for each write and each
// setParam; the audio thread waits in the capture read, and each write gives
// the lock back at once, so the setParam finds it free
bool AudioEngine::set_dsp_gain(float gain)
{
    return agm_mixer.set_gain_param(gain_to_q13(gain));
}

// Rounded to the nearest Q13 value, and kept in the 16 bits the module takes
uint16_t AudioEngine::gain_to_q13(float gain)
{
    const long q13 = std::lrint(gain * (1 << gain_q_bits));

    return static_cast<uint16_t>(std::clamp(q13, 0L, long{UINT16_MAX}));
}

// The formats the conversion handles: bytes per sample and a printable name
bool AudioEngine::describe_format(pcm_format format, unsigned int &bytes,
                                  const char *&name)
{
    switch (format) {
    case PCM_FORMAT_S16_LE:  bytes = 2; name = "S16_LE";  return true;
    case PCM_FORMAT_S24_3LE: bytes = 3; name = "S24_3LE"; return true;
    case PCM_FORMAT_S24_LE:  bytes = 3; name = "S24_LE";  return true;
    case PCM_FORMAT_S32_LE:  bytes = 4; name = "S32_LE";  return true;
    default:                 return false;
    }
}

// A stream gets a mixer path only if the XML file and its name are both set
bool AudioEngine::apply_mixer_paths(const engine_config &cfg)
{
    const bool use_xml   = cfg.mixer_paths_xml && *cfg.mixer_paths_xml;
    const bool cap_path  = use_xml && cfg.cap_mixer_path && *cfg.cap_mixer_path;
    const bool play_path = use_xml && cfg.play_mixer_path &&
                           *cfg.play_mixer_path;

    printf("mixer paths  : capture %s, playback %s\n\n",
           cap_path ? cfg.cap_mixer_path : "none",
           play_path ? cfg.play_mixer_path : "none");

    if (!cap_path && !play_path)
        return true;

    if (!hw_mixer.open(cfg.mixer_paths_xml, cfg.physical_card))
        return false;

    if (play_path && !hw_mixer.apply_path(cfg.play_mixer_path))
        return false;

    if (cap_path && !hw_mixer.apply_path(cfg.cap_mixer_path))
        return false;

    return true;
}

// Each stream's graph runs from its frontend, on the virtual card, to its
// backend, on the physical card
bool AudioEngine::setup_graphs(const engine_config &cfg)
{
    if (!agm_mixer.open(cfg.card_defs_xml, cfg.backend_conf_xml,
                        cfg.virtual_card))
        return false;

    // Each stream's rate, channels and bits: the capture MFC outputs them
    if (!agm_mixer.setup_graph(cfg.cap_virtual_device, cfg.physical_card,
                               cfg.cap_physical_device, true,
                               cfg.cap_graph_kvs, cfg.rate, cfg.cap_channels,
                               cap_bytes_per_sample * 8) ||
        !agm_mixer.setup_graph(cfg.play_virtual_device, cfg.physical_card,
                               cfg.play_physical_device, false,
                               cfg.play_graph_kvs, cfg.rate,
                               cfg.play_channels, play_bytes_per_sample * 8))
        return false;

    printf("\n");

    return true;
}

// Opens a stream and reports what the driver granted: a ready pcm, or nullptr
pcm *AudioEngine::open_stream(unsigned int card, unsigned int device,
                              unsigned int flags, pcm_config &config)
{
    const bool  capture = flags & PCM_IN;
    const char *name    = capture ? "capture" : "playback";
    const char *label   = capture ? "cap " : "play";

    pcm *stream = pcm_open(card, device, flags, &config);
    if (!pcm_is_ready(stream)) {
        fprintf(stderr, "FAIL: cannot open %s %u,%u: %s\n", name, card, device,
                pcm_get_error(stream));
        pcm_close(stream);
        return nullptr;
    }

    // What the driver granted is in the pcm: config still holds the request
    const pcm_config *granted = pcm_get_config(stream);
    printf("%s request : %6u frames x %u\n",
           label, config.period_size, config.period_count);
    printf("%s granted : %6u frames x %u\n",
           label, granted->period_size, granted->period_count);

    if (granted->period_size  == config.period_size &&
        granted->period_count == config.period_count)
        return stream;

    // Set the stream again with the granted sizes, for the stop threshold
    config.period_size  = granted->period_size;
    config.period_count = granted->period_count;

    if (pcm_set_config(stream, &config) != 0) {
        fprintf(stderr, "FAIL: cannot set %s %u,%u: %s\n", name, card, device,
                pcm_get_error(stream));
        pcm_close(stream);
        return nullptr;
    }

    return stream;
}

// The PCMs close here; agm_mixer and hw_mixer clean up after, as members
AudioEngine::~AudioEngine()
{
    if (cap_pcm && pcm_close(cap_pcm) < 0)
        fprintf(stderr, "FAIL: capture pcm_close returned an error\n");

    if (play_pcm && pcm_close(play_pcm) < 0)
        fprintf(stderr, "FAIL: playback pcm_close returned an error\n");

    delete[] play_block_float;
    delete[] cap_block_float;
    delete[] play_block_raw;
    delete[] cap_block_raw;
}

// Raw bytes -> sign-extended integer -> float in [-1, 1]
void AudioEngine::convert_to_float()
{
    const unsigned int bits     = cap_bytes_per_sample * 8;
    const uint32_t     sign_bit = 1u << (bits - 1);
    const uint32_t     ext_mask = ~(sign_bit | (sign_bit - 1));

    for (unsigned int i = 0; i < cap_samples_per_block; i++) {
        const unsigned int sample_start = i * cap_bytes_per_sample_container;

        uint32_t sample = 0;

        for (unsigned int b = 0; b < cap_bytes_per_sample; b++)
            sample |= static_cast<uint32_t>(cap_block_raw[sample_start + b])
                      << (8 * b);

        if (sample & sign_bit)
            sample |= ext_mask;

        cap_block_float[i] =
            static_cast<float>(static_cast<int32_t>(sample) / cap_scale);
    }
}

// Float -> clamped, rounded integer -> raw bytes
void AudioEngine::convert_to_raw()
{
    for (unsigned int i = 0; i < play_samples_per_block; i++) {
        const float x = std::fmin(std::fmax(play_block_float[i], -1.0f), 1.0f);
        const long  q = std::lrint(x * play_scale);

        const unsigned int sample_start = i * play_bytes_per_sample_container;

        for (unsigned int b = 0; b < play_bytes_per_sample; b++)
            play_block_raw[sample_start + b] = q >> (8 * b);
    }
}

// Silence up to the start threshold, so playback starts with a margin
bool AudioEngine::prime_playback()
{
    const unsigned int bytes_per_frame = ctx.out_channels
                                         * play_bytes_per_sample_container;

    unsigned char *silence =
        new unsigned char[threshold_frames * bytes_per_frame]();

    const int ret = pcm_writei(play_pcm, silence, threshold_frames);

    delete[] silence;

    if (ret < 0) {
        fprintf(stderr, "FAIL: priming write: %s\n", pcm_get_error(play_pcm));
        return false;
    }

    return true;
}

// Read a block, render it, write it. The read sets the pace: the file player
// does not use the capture, which is there so that the loop waits in the read
// and not in the write. A frontend never reports an overrun or underrun: any
// error stops the engine
bool AudioEngine::run()
{
    if (!prime_playback())
        return false;

    while (running) {
        if (pcm_readi(cap_pcm, cap_block_raw, ctx.block_size) < 0) {
            fprintf(stderr, "\nFAIL: read: %s\n", pcm_get_error(cap_pcm));
            return false;
        }

        convert_to_float();

        render(ctx);

        convert_to_raw();

        if (pcm_writei(play_pcm, play_block_raw, ctx.block_size) < 0) {
            fprintf(stderr, "\nFAIL: write: %s\n", pcm_get_error(play_pcm));
            return false;
        }
    }

    return true;
}
