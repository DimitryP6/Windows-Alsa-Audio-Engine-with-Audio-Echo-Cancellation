#include "file_player_engine.h"

#include <sndfile.h>

#include <cstdio>

bool FilePlayerEngine::load(const char *file, const engine_config &cfg)
{
    SF_INFO info = {};

    SNDFILE *sndfile = sf_open(file, SFM_READ, &info);
    if (!sndfile) {
        fprintf(stderr, "FAIL: cannot open %s: %s\n", file,
                sf_strerror(nullptr));
        return false;
    }

    // The file plays as it is: its rate and channels must be the engine's
    if (static_cast<unsigned int>(info.samplerate) != cfg.rate ||
        static_cast<unsigned int>(info.channels) != cfg.play_channels) {
        fprintf(stderr, "FAIL: %s is %d Hz, %d ch, the engine %u Hz, %u ch\n",
                file, info.samplerate, info.channels, cfg.rate,
                cfg.play_channels);
        sf_close(sndfile);
        return false;
    }

    // The whole file in memory, as floats
    file_frames = static_cast<unsigned int>(info.frames);
    file_samples.assign(file_frames * cfg.play_channels, 0.0f);

    const sf_count_t frames_read =
        sf_readf_float(sndfile, file_samples.data(), info.frames);
    sf_close(sndfile);

    if (frames_read != info.frames) {
        fprintf(stderr, "FAIL: cannot read %s\n", file);
        return false;
    }

    printf("file         : %s, %u frames -> %.2f s\n", file, file_frames,
           static_cast<double>(file_frames) / cfg.rate);

    return true;
}

void FilePlayerEngine::render(const AudioContext &ctx)
{
    // Drain the FIFO: the newest message wins
    ControlMessage msg      = {};
    bool           received = false;

    while (control_fifo.pop(msg))
        received = true;

    if (received)
        playing = msg.playing;

    // The file at full scale: the gain module on the DSP sets the volume.
    // Stopped means muted: the file keeps looping
    const float gain = playing ? 1.0f : 0.0f;

    // The next block of the file, straight into the output block: both are
    // interleaved
    for (unsigned int n = 0; n < ctx.block_size; n++) {
        for (unsigned int c = 0; c < ctx.out_channels; c++)
            ctx.block_out[n * ctx.out_channels + c] =
                gain * file_samples[read_frame * ctx.out_channels + c];

        if (++read_frame == file_frames)
            read_frame = 0;
    }
}
