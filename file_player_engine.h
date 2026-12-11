#ifndef FILE_PLAYER_ENGINE_H
#define FILE_PLAYER_ENGINE_H

#include "engine.h"
#include "fifo.h"

#include <atomic>
#include <vector>

// This app's engine: AudioEngine plus a file player, controlled through a
// FIFO
class FilePlayerEngine : public AudioEngine {
public:
    // Reads the whole file, before the engine runs
    bool load(const char *file, const engine_config &cfg);

    // The control thread's way in
    bool push_control(const ControlMessage &msg)
    {
        return control_fifo.push(msg);
    }

    // For the control thread: whether the audio thread is playing
    bool is_playing() { return playing; }

private:
    // override: the compiler checks that it replaces AudioEngine's render()
    void render(const AudioContext &ctx) override;

    // Written by render(), read by the control thread: atomic
    std::atomic<bool> playing = true;

    // The file, interleaved like the output block, and the next frame to play
    std::vector<float> file_samples;
    unsigned int       file_frames = 0;
    unsigned int       read_frame  = 0;

    ControlFifo control_fifo;
};

#endif
