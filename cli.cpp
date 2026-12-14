#include "cli.h"
#define OPTPARSE_IMPLEMENTATION
#include "optparse.h"
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>


/**
 * Returns the command line name of a mode.
 * @param mode is the mode.
 * @return the name -m takes for it.
 */
static const char *mode_name(Mode mode) {
  switch (mode) {
    case Mode::AEC:
      return "aec";
    case Mode::AFC:
      return "afc";
    case Mode::KARAOKE:
      return "karaoke";
  }
  return "?";
}
/**
 * Prints the usage, with the defaults in brackets. Used for -h, and after a bad option.
 * @param prog is the program's name.
 * @param cfg is the default engine configuration.
 * @param settings are the default karaoke settings.
 */
static void print_usage(const char *prog, const engine_config &cfg, const KaraokeSettings &settings) {
  printf("usage: %s [options]\n\n", prog);
  printf("  -m, --mode=MODE        aec | afc | karaoke           [%s]\n", mode_name(settings.mode));
  printf("  -i, --input=FILE       file played in aec, karaoke   [%s]\n", settings.input_file);
  printf("  -t, --taps-ms=MS       canceller length in ms        [%.0f]\n", settings.filter_ms);
  printf("  -g, --gain=DB          starting loop gain G in dB    [%.0f]\n", settings.start_gain_db);
  printf("  -p, --period=FRAMES    period size, both streams     [%u]\n", cfg.period_size);
  printf("  -n, --periods=COUNT    period count (board)          [%u]\n", cfg.period_count);
  printf("  -r, --rate=HZ          sample rate in Hz             [%u]\n", cfg.rate);
  printf("  -h, --help             show this help and exit\n");
}
/**
 * Parses a positive whole number. Prints a FAIL when it is bad.
 * @param arg is the option's argument.
 * @param what names the option, for the FAIL message.
 * @param out is where the number is written to.
 * @return whether the argument was a positive whole number.
 */
static bool opt_uint(const char *arg, const char *what, unsigned int *out) {
  char *end = nullptr;
  const long value = std::strtol(arg, &end, 10);
  if (end == arg || *end != '\0' || value <= 0 || value > UINT_MAX) {
    fprintf(stderr, "FAIL: bad %s '%s' (must be a positive number)\n\n", what, arg);
    return false;
  }
  *out = static_cast<unsigned int>(value);
  return true;
}
/**
 * Parses a decimal number, which can be negative (a gain in dB). Prints a FAIL when it is bad.
 * @param arg is the option's argument.
 * @param what names the option, for the FAIL message.
 * @param out is where the number is written to.
 * @return whether the argument was a number.
 */
static bool opt_float(const char *arg, const char *what, float *out) {
  char *end = nullptr;
  const float value = std::strtof(arg, &end);
  if (end == arg || *end != '\0') {
    fprintf(stderr, "FAIL: bad %s '%s' (must be a number)\n\n", what, arg);
    return false;
  }
  *out = value;
  return true;
}
/**
 * Parses a mode name. Prints a FAIL when it is not one.
 * @param arg is the option's argument.
 * @param out is where the mode is written to.
 * @return whether the argument named a mode.
 */
static bool opt_mode(const char *arg, Mode *out) {
  if (std::strcmp(arg, "aec") == 0) {
    *out = Mode::AEC;
    return true;
  }
  if (std::strcmp(arg, "afc") == 0) {
    *out = Mode::AFC;
    return true;
  }
  if (std::strcmp(arg, "karaoke") == 0) {
    *out = Mode::KARAOKE;
    return true;
  }
  fprintf(stderr, "FAIL: bad mode '%s' (must be aec, afc or karaoke)\n\n", arg);
  return false;
}
ParseResult parse_args(int argc, char **argv, engine_config *cfg, KaraokeSettings *settings) {
  static const struct optparse_long long_options[] = {
    { "mode", 'm', OPTPARSE_REQUIRED },
    { "input", 'i', OPTPARSE_REQUIRED },
    { "taps-ms", 't', OPTPARSE_REQUIRED },
    { "gain", 'g', OPTPARSE_REQUIRED },
    { "period", 'p', OPTPARSE_REQUIRED },
    { "periods", 'n', OPTPARSE_REQUIRED },
    { "rate", 'r', OPTPARSE_REQUIRED },
    { "help", 'h', OPTPARSE_NONE },
    { nullptr, 0, OPTPARSE_NONE },
  };
  // Kept for the usage, before the options change them.
  const engine_config default_cfg = *cfg;
  const KaraokeSettings default_settings = *settings;
  (void)argc;
  struct optparse opts;
  optparse_init(&opts, argv);
  // First, go through the options until one is bad or none are left.
  bool ok = true;
  int option;
  while (ok && (option = optparse_long(&opts, long_options, nullptr)) != -1) {
    switch (option) {
      case 'm':
        ok = opt_mode(opts.optarg, &settings->mode);
        break;
      case 'i':
        settings->input_file = opts.optarg;
        break;
      case 't':
        ok = opt_float(opts.optarg, "filter length", &settings->filter_ms);
        if (ok && settings->filter_ms <= 0.0f) {
          fprintf(stderr, "FAIL: bad filter length '%s' (must be positive)\n\n", opts.optarg);
          ok = false;
        }
        break;
      case 'g':
        ok = opt_float(opts.optarg, "gain", &settings->start_gain_db);
        break;
      case 'p':
        ok = opt_uint(opts.optarg, "period size", &cfg->period_size);
        break;
      case 'n':
        ok = opt_uint(opts.optarg, "period count", &cfg->period_count);
        break;
      case 'r':
        ok = opt_uint(opts.optarg, "sample rate", &cfg->rate);
        break;
      case 'h':
        print_usage(argv[0], default_cfg, default_settings);
        return PARSE_HELP;
      default:
        fprintf(stderr, "FAIL: %s\n\n", opts.errmsg);
        ok = false;
        break;
    }
  }
  // Second, nothing is taken without an option in front of it.
  const char *extra = ok ? optparse_arg(&opts) : nullptr;
  if (extra) {
    fprintf(stderr, "FAIL: unexpected argument '%s'\n\n", extra);
    ok = false;
  }
  // Lastly, show the usage after any mistake.
  if (!ok) {
    print_usage(argv[0], default_cfg, default_settings);
    return PARSE_ERROR;
  }
  return PARSE_OK;
}
