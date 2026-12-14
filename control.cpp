#include "control.h"
#include <cmath>
#include <cstdio>


// The loop gain G moves 1 dB per key, between these limits.
constexpr float step_db = 1.0f;
constexpr float min_gain_db = -60.0f;
constexpr float max_gain_db = 20.0f;


/**
 * Prints the engine's meters, read from its atomics.
 * @param engine is the KaraokeEngine to read the meters of.
 */
static void print_meters(KaraokeEngine *engine) {
  // First, the ERLE, but only once the mic is far enough above the noise floor to mean anything.
  if (engine->erle_valid())
    printf("ERLE %5.1f dB", engine->erle_db());
  else
    printf("ERLE   --   ");
  // Second, the levels and the state of every control.
  printf(" | mic %6.1f dBFS | out %6.1f dBFS%s | G %5.1f dB | canceller %s | shift %s\n",
          engine->mic_level_db(), engine->out_level_db(),
          engine->limiting() ? " LIMITING" : "",
          engine->get_gain_db(), engine->canceller_on() ? "on " : "off",
          engine->shift_enabled() ? "on" : "off");
  // Lastly, how long render() takes against the period's budget.
  printf("render %.2f ms avg / %.2f ms max | xruns %u\n",
          engine->render_avg_ms(), engine->render_max_ms(), engine->xruns());
}
void run_controls(KaraokeEngine *engine) {
  int key;
  while ((key = getchar()) != EOF) {
    switch (key) {
      // s / x: the loop gain G up or down, read by render() at its next period.
      case 's':
      case 'x': {
        float gain_db = engine->get_gain_db() + ((key == 's') ? step_db : -step_db);
        gain_db = std::fmin(std::fmax(gain_db, min_gain_db), max_gain_db);
        engine->set_gain_db(gain_db);
        printf("G %.1f dB\n", gain_db);
        break;
      }
      // space: silence both the file and the mic loop, or bring them back.
      case ' ':
        engine->toggle_mute();
        printf("%s\n", engine->is_muted() ? "muted" : "playing");
        break;
      // a: play back the canceller's error, or the raw mic, to hear the howl without it.
      case 'a':
        engine->toggle_canceller();
        printf("canceller in the loop: %s\n", engine->canceller_on() ? "on" : "off");
        break;
      // f: the decorrelating frequency shift on the played-back mic.
      case 'f':
        engine->toggle_shift();
        printf("frequency shift: %s\n", engine->shift_enabled() ? "on" : "off");
        break;
      // r: forget the room. render() zeroes the canceller at its next period.
      case 'r':
        engine->request_reset();
        printf("canceller reset\n");
        break;
      case 'e':
        print_meters(engine);
        break;
      case 'q':
        engine->stop();
        return;
      default:
        break;
    }
  }
}
