#include "control.h"

#include <cmath>
#include <cstdio>

// The gain module starts at the gain set in QACT
constexpr float qact_gain = 0.5f;

// 1 dB per key, between -60 dB and +6 dB
constexpr float step_db = 1.0f;
constexpr float min_db  = -60.0f;
constexpr float max_db  = 6.0f;

void run_controls(FilePlayerEngine *engine)
{
    float gain_db = 20.0f * std::log10(qact_gain);

    int key;

    while ((key = getchar()) != EOF) {
        switch (key) {
        // s / x: a new gain for the gain module, sent through the engine
        case 's':
        case 'x': {
            gain_db += (key == 's') ? step_db : -step_db;
            gain_db  = std::fmin(std::fmax(gain_db, min_db), max_db);

            const float gain = std::pow(10.0f, gain_db / 20.0f);

            if (engine->set_dsp_gain(gain))
                printf("gain module %.1f dB (0x%04X in Q13)\n", gain_db,
                       AudioEngine::gain_to_q13(gain));
            break;
        }

        // space: stop / start, through the FIFO to the audio thread
        case ' ': {
            ControlMessage msg = {};
            msg.playing = !engine->is_playing();

            if (!engine->push_control(msg))
                fprintf(stderr, "WARNING: FIFO full, message dropped\n");

            printf("%s\n", msg.playing ? "playing" : "stopped");
            break;
        }

        case 'q':
            engine->stop();
            return;

        default:
            break;
        }
    }
}
