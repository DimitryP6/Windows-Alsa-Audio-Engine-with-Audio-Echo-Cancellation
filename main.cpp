/* MUST5973 ST: Audio Software Architecture and Design
 * Northeastern University — Fall 2026
 * Victor Zappi, 2026
 *
 * Final project: an acoustic echo and feedback canceller.
 * 
 * One NLMS filter across three modes:
 * AEC: plays a file, and cancels its echo from the microphone (open loop).
 * AFC: plays the microphone itself, and keeps the loop from howling (closed loop).
 * KARAOKE: both of the above approaches, through the same filter.
 * 
 * Board: make.
 * Windows: g++ -std=c++20 -Wall -O3 -ffast-math -march=native main.cpp engine.cpp karaoke_engine.cpp \
 *          aec.cpp freq_shifter.cpp wav_io.cpp cli.cpp control.cpp windows_backend.cpp \
 *          -lsndfile -lole32 -lavrt -o karaoke_app.exe
 * 
 * run: ./karaoke_app [-m mode] [-i file] [-t ms] [-g dB] [-p frames] [-n count] [-r rate] (-h for help)
 * keys (+ Enter): s/x for loop gain, space for mute, a for the canceller being in the loop,
 *                  f for frequency shift, r for canceller reset, e for metrics, and q for quit.
 */


#include "karaoke_engine.h"
#include "cli.h"
#include "control.h"
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#ifndef _WIN32
#include <acdbdata/kvh2xml.h>
#include <pthread.h>
#include <signal.h>
#endif
#include "thread_priority.h"


// The app's engine.
static KaraokeEngine *engine = nullptr;
// The defaults; the command line can change them (-h).
static engine_config config = {
    .rate = 48000,
    .period_size = 960,
    .period_count = 4,
    // The mic is mono.
    .cap_channels = 1,
    .play_channels = 2,
    .cap_format = PCM_FORMAT_S16_LE,
    .play_format = PCM_FORMAT_S16_LE,
#ifndef _WIN32
    // Each stream's frontend on the virtual card, and the backend its graph
    // runs to on the physical card; the capture is the board's mic.
    .virtual_card = 100,
    .physical_card = 0,
    .play_virtual_device = 100,
    .play_physical_device = 2,
    .cap_virtual_device = 101,
    .cap_physical_device = 3,
    // AGM's XML files: each virtual card's frontends, the backends' configs.
    .card_defs_xml = "/etc/card-defs.xml",
    .backend_conf_xml = "/etc/backend_conf.xml",
    // The XML file and each stream's path; "" sets no path.
    .mixer_paths_xml = "/etc/mixer_paths_QCS6490_RB3Gen2.xml",
    .cap_mixer_path = "speaker-mic",
    .play_mixer_path = "speaker",
    // Both use cases are fixed: the mic, raw, and instance 1 on the speaker.
    .cap_graph_kvs = {
        { DEVICETX, SPEAKER_MIC },
        { STREAMTX, RAW_RECORD },
    },
    .play_graph_kvs = {
        { STREAMRX, PCM_LL_PLAYBACK },
        { INSTANCE, INSTANCE_1 },
        { DEVICERX, SPEAKER },
    },
#endif
};
// Default karaoke settings, which the command line can change.
static KaraokeSettings settings = {
    .mode = Mode::AEC,
    .input_file = "dry_percussions.wav",
    .filter_ms = 150.0f,
    .music_level = 0.5f,
    .start_gain_db = -30.0f,
};
/**
 * Stops the engine on Ctrl-C.
 */
static void on_sigint(int)
{
    if (engine)
        engine->stop();
}
/**
 * Installs on_sigint for Ctrl-C.
 * @return 0 on success, -1 on failure.
 */
static int install_sigint_handler()
{
#ifdef _WIN32
    return (std::signal(SIGINT, on_sigint) == SIG_ERR) ? -1 : 0;
#else
    struct sigaction sa = {};
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    return sigaction(SIGINT, &sa, nullptr);
#endif
}
/**
 * Starts the audio thread.
 * @param engine is the engine to run.
 * @param run_ok is where whether the run ended cleanly is written to.
 */
static void start_engine(KaraokeEngine *engine, bool *run_ok)
{
    void *handle = raise_audio_priority();
    *run_ok = engine->run();
    restore_audio_priority(handle);
}
/**
 * Starts the control thread.
 * @param engine is the engine that the keys control.
 */
static void start_controls(KaraokeEngine *engine)
{
    raise_control_priority();
    run_controls(engine);
}
int main(int argc, char **argv)
{
    switch (parse_args(argc, argv, &config, &settings)) {
        case PARSE_HELP:  return EXIT_SUCCESS;
        case PARSE_ERROR: return EXIT_FAILURE;
        case PARSE_OK:    break;
    }
    if (install_sigint_handler() < 0) {
        fprintf(stderr, "FAIL: cannot install SIGINT handler\n");
        return EXIT_FAILURE;
    }
    // Print the application title.
    const char *mode_names[] = { "AEC", "AFC", "KARAOKE" };
    printf("Echo / Feedback Canceller - modes %s\n\n", mode_names[static_cast<int>(settings.mode)]);
    // Try to set up the engine.
    engine = new KaraokeEngine(settings);
    if (!engine->setup(config))
        return EXIT_FAILURE;
    engine->configure(config);
    if (!engine->is_ready())
        return EXIT_FAILURE;
    // Print settings after successful setup.
    printf("s / x : loop gain G up / down 1 dB (afc, karaoke)\n");
    printf("space : mute / unmute\n");
    printf("a     : canceller in the loop on / off (afc, karaoke)\n");
    printf("f     : frequency shift on / off (afc, karaoke)\n");
    printf("r     : reset the canceller\n");
    printf("e     : meters\n");
    printf("q     : quit\n");
    printf("press Enter after each key\n\n");
    printf("starting the engine. Keep the volume LOW.\n");
    // Setup the threads.
    bool run_ok = false;
    std::thread audio_thread(start_engine, engine, &run_ok);
    std::thread control_thread(start_controls, engine);
    audio_thread.join();
    // Stop the control thread, which may be blocked in getchar().
#ifdef _WIN32
    control_thread.detach(); // Windows does not support pthread cancel.
#else
    const int cancel_ret = pthread_cancel(control_thread.native_handle());
    if (cancel_ret != 0)
        fprintf(stderr, "FAIL: cannot cancel control thread: %s\n",
                strerror(cancel_ret));

    control_thread.join();
#endif
    if (run_ok)
        engine->save_recordings(config.rate);
#ifndef _WIN32
    delete engine;
#endif
    if (!run_ok)
        return EXIT_FAILURE;
    printf("\nEngine stopped cleanly :)\n");
    return EXIT_SUCCESS;
}