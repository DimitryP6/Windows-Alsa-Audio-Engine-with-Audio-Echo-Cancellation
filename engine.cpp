#include "engine.h"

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


    // Playback starts primed with a capture period plus a block, and the ring
    // has room for more: each write finds room at once, and the loop waits
    // only in the capture read
    threshold_frames = 2 * cfg.period_size;
    this->cfg = cfg;
    this->ready = true;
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

// Read a block, render it, write it. The read sets the pace: the file player
// does not use the capture, which is there so that the loop waits in the read
// and not in the write. A frontend never reports an overrun or underrun: any
// error stops the engine
bool AudioEngine::run()
{
    this->backend = create_backend();
    bool ok = this->backend->open(cfg, this->threshold_frames) 
                                && this->backend->prime(this->threshold_frames)
                                && this->backend->start()

    while (ok && running) {
        const Result read_result = this->backend->read(this->cap_block_raw, this->ctx.block_size);
        if (read_result == BACKEND_XRUN) {
            this->xrun_count.fetch_add(1);
            continue;
        } else if (read_result == BACKEND_FAIL) {
            ok = false;
            break;
        }

        convert_to_float();
        render(ctx);
        convert_to_raw();

        const Result write_result = this->backend->write(this->play_block_raw, tihs->block_size);
        if (write_result == BACKEND_XRUND) {
            this->xrun_count.fetch_add(1);
            continue;
        } else if (write_result == BACKEND_FAIL) {
            ok = false;
            break;
        }
    }
    delete this->backend;
    this->backend = nullptr;
    return ok;
}
