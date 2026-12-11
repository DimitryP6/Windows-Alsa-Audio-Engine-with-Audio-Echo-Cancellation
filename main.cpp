/* MUST5973 ST: Audio Software Architecture and Design
 * Northeastern University — Fall 2026
 * Victor Zappi, 2026
 *
 * Unit 5 — Class 17: A Custom DSP Module, Part 2
 *
 * 0_file_player — a file player, with our gain module on the DSP
 *
 * It loops dry_percussions.wav through the playback graph of instance 1,
 * whose stream subgraph now runs our gain module after the PCM converter.
 * The module's gain is the only volume control: it starts at the value set
 * in QACT, and s / x change it while the graph runs. Each key sends the
 * module a setParam, addressed to the instance ID that QACT gave the module
 * in the graph. The keys send nothing until set_gain_param(), in
 * agm_mixer.cpp, is complete (EDIT 0 and EDIT 1).
 *
 * The engine also opens the mic, through a fixed capture graph, and never
 * uses what it reads: the read is where the audio thread waits. AGM takes
 * the playback session's lock for each write and each setParam, and a write
 * that waits for room keeps it. With the wait in the read, each write gives
 * the lock back at once, and the control thread's setParam gets through.
 *
 * Both graphs are fixed, below. The runs. 16-bit samples, through the
 * module's 16-bit path:
 *   ./0_file_player
 * 32-bit samples, through its 32-bit path:
 *   ./0_file_player -f 4
 * Either way, the MFC converts the stream to the backend's format.
 *
 * main.cpp — the engine configuration, the signal handler, the two thread
 *            functions and the app's engine
 *
 * build: make
 * run:   ./0_file_player [-p frames] [-n count] [-c channels]
 *                        [-f spec] [-r rate] [-V card] [-P card]
 *                        [-o FRONTEND,BACKEND] [-m path] [-x file]
 *                        (-h for help)
 *        then s/x (gain module), space (stop / start) or q (quit), each
 *        + Enter
 * kill:  pkill -f 0_file_player   (from a second shell, if it hangs)
 */

#include "file_player_engine.h"
#include "cli.h"
#include "control.h"

#include <acdbdata/kvh2xml.h>
#include <tinyalsa/pcm.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <signal.h>
#include <thread>

// The defaults; the command line can change them (-h)
static engine_config config = {
    // Each stream's frontend on the virtual card, and the backend its graph
    // runs to on the physical card; the capture is the board's mic
    .virtual_card         = 100,
    .physical_card        = 0,
    .play_virtual_device  = 100,
    .play_physical_device = 2,
    .cap_virtual_device   = 101,
    .cap_physical_device  = 3,

    // AGM's XML files: each virtual card's frontends, the backends' configs
    .card_defs_xml        = "/etc/card-defs.xml",
    .backend_conf_xml     = "/etc/backend_conf.xml",

    .rate                 = 48000,
    .period_size          = 960,
    .period_count         = 4,
    // The mic is mono
    .cap_channels         = 1,
    .play_channels        = 2,
    .cap_format           = PCM_FORMAT_S16_LE,
    .play_format          = PCM_FORMAT_S16_LE,

    // The XML file and each stream's path; "" sets no path
    .mixer_paths_xml      = "/etc/mixer_paths_QCS6490_RB3Gen2.xml",
    .cap_mixer_path       = "speaker-mic",
    .play_mixer_path      = "speaker",

    // Both use cases are fixed: the mic, raw, and instance 1 on the speaker,
    // the playback graph with our gain module
    .cap_graph_kvs        = {
        { DEVICETX,    SPEAKER_MIC     },
        { STREAMTX,    RAW_RECORD      },
    },
    .play_graph_kvs       = {
        { STREAMRX,    PCM_LL_PLAYBACK },
        { INSTANCE,    INSTANCE_1      },
        { DEVICERX,    SPEAKER         },
    },
};

// Read from the folder the app runs in
constexpr const char *input_file = "dry_percussions.wav";

// The app's engine: AudioEngine plus the file player
static FilePlayerEngine engine;

// Ctrl-C stops the engine, which then shuts down cleanly
static void on_sigint(int)
{
    engine.stop();
}

static int install_sigint_handler()
{
    struct sigaction sa = {};

    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;

    return sigaction(SIGINT, &sa, nullptr);
}

// Audio thread: top real-time priority, then the engine's loop
static void start_engine(FilePlayerEngine *engine, bool *run_ok)
{
    sched_param param = {};
    param.sched_priority = 99;

    const int ret = pthread_setschedparam(pthread_self(), SCHED_FIFO, &param);
    if (ret != 0)
        fprintf(stderr, "WARNING: cannot set audio thread priority: %s\n",
                strerror(ret));

    *run_ok = engine->run();
}

// Control thread: just below the audio, then the keyboard loop
static void start_controls(FilePlayerEngine *engine)
{
    sched_param param = {};
    param.sched_priority = 90;

    const int ret = pthread_setschedparam(pthread_self(), SCHED_FIFO, &param);
    if (ret != 0)
        fprintf(stderr, "WARNING: cannot set control thread priority: %s\n",
                strerror(ret));

    run_controls(engine);
}

int main(int argc, char **argv)
{
    switch (parse_args(argc, argv, &config)) {
    case PARSE_HELP:  return EXIT_SUCCESS;
    case PARSE_ERROR: return EXIT_FAILURE;
    case PARSE_OK:    break;
    }

    if (install_sigint_handler() < 0) {
        fprintf(stderr, "FAIL: cannot install SIGINT handler\n");
        return EXIT_FAILURE;
    }

    printf("File Player — Class 17: A Custom DSP Module, Part 2\n\n");

    // The file first: no graph is set up if it fails
    if (!engine.load(input_file, config))
        return EXIT_FAILURE;

    // Applies the mixer paths, connects the graphs, then opens the PCMs
    engine.configure(config);

    if (!engine.is_ready())
        return EXIT_FAILURE;

    printf("s / x : gain module up / down 1 dB\n");
    printf("space : stop / start\n");
    printf("q     : quit\n");
    printf("press Enter after each key\n\n");

    printf("starting the engine\n");
    printf("Ctrl-C to stop.\n");

    // One thread for the audio, one for the keys
    bool run_ok = false;

    std::thread audio_thread(start_engine, &engine, &run_ok);
    std::thread control_thread(start_controls, &engine);

    audio_thread.join();

    // The control thread may be blocked in getchar(): cancel it, then join it
    const int cancel_ret = pthread_cancel(control_thread.native_handle());
    if (cancel_ret != 0)
        fprintf(stderr, "FAIL: cannot cancel control thread: %s\n",
                strerror(cancel_ret));

    control_thread.join();

    if (!run_ok)
        return EXIT_FAILURE;

    printf("\nEngine stopped cleanly (:\n");

    return EXIT_SUCCESS;
}
