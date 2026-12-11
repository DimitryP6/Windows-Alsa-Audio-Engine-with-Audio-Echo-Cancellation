#include "cli.h"

#define OPTPARSE_IMPLEMENTATION
#include "optparse.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <climits>
#include <cstring>

// The numbers -f takes, and the formats they select
struct FormatSpec {
    int          spec;
    pcm_format   pcm;
    const char  *name;
};

static const FormatSpec formats[] = {
    {  2, PCM_FORMAT_S16_LE,  "S16_LE"  },
    {  3, PCM_FORMAT_S24_3LE, "S24_3LE" },
    { -3, PCM_FORMAT_S24_LE,  "S24_LE"  },
    {  4, PCM_FORMAT_S32_LE,  "S32_LE"  },
};

constexpr unsigned int num_formats = sizeof(formats) / sizeof(formats[0]);

// Find a format by -f number, or by pcm_format
static const FormatSpec *lookup_spec(int spec)
{
    for (unsigned int i = 0; i < num_formats; i++)
        if (formats[i].spec == spec)
            return &formats[i];

    return nullptr;
}

static const FormatSpec *lookup_format(pcm_format format)
{
    for (unsigned int i = 0; i < num_formats; i++)
        if (formats[i].pcm == format)
            return &formats[i];

    return nullptr;
}

// For -h, and after a bad option
static void print_usage(const char *prog, const engine_config &defaults)
{
    printf("usage: %s [options]\n\n", prog);

    printf("  -V, --virtual-card=CARD             "
           "virtual card              [%u]\n",
           defaults.virtual_card);
    printf("  -P, --physical-card=CARD            "
           "physical card             [%u]\n",
           defaults.physical_card);
    printf("  -o, --playback=FRONTEND,BACKEND     "
           "playback devices          [%u,%u]\n",
           defaults.play_virtual_device, defaults.play_physical_device);
    printf("  -p, --period=FRAMES                 "
           "period size, both streams [%u]\n",
           defaults.period_size);
    printf("  -n, --periods=COUNT                 "
           "period count              [%u]\n",
           defaults.period_count);
    printf("  -r, --rate=HZ                       "
           "sample rate in Hz         [%u]\n",
           defaults.rate);
    printf("  -f, --format=SPEC                   "
           "playback format           [%d]\n",
           lookup_format(defaults.play_format)->spec);
    printf("  -c, --channels=COUNT                "
           "playback channels         [%u]\n",
           defaults.play_channels);
    printf("  -m, --mixer-path=PATH               "
           "playback mixer path       [%s]\n",
           defaults.play_mixer_path);
    printf("  -x, --mixer-xml=FILE                "
           "mixer paths XML file      [%s]\n",
           defaults.mixer_paths_xml);
    printf("  -h, --help                          "
           "show this help and exit\n\n");

    printf("  -o takes two devices: the frontend to open, a pcm of the\n");
    printf("  virtual card, then the backend its graph runs to, a pcm of\n");
    printf("  the physical card\n\n");

    printf("  -m takes a path name from the -x file; -m \"\" or -x \"\"\n");
    printf("  sets no path\n\n");

    printf("  SPEC   format\n");
    printf("  ----   ------\n");

    for (unsigned int i = 0; i < num_formats; i++)
        printf("  %4d   %s\n", formats[i].spec, formats[i].name);
}

// Parsers for one option's argument; each prints a FAIL when it is bad
static bool to_long(const char *s, long *out)
{
    char *end = nullptr;

    *out = strtol(s, &end, 10);

    return end != s && *end == '\0';
}

static bool opt_uint(const char *arg, const char *what, unsigned int *out)
{
    long value = 0;

    if (!to_long(arg, &value) || value <= 0 || value > UINT_MAX) {
        fprintf(stderr, "FAIL: bad %s '%s' (must be a positive number)\n\n",
                what, arg);
        return false;
    }

    *out = static_cast<unsigned int>(value);

    return true;
}

// A card number: card 0 counts too
static bool opt_card(const char *arg, const char *what, unsigned int *out)
{
    char      *end   = nullptr;
    const long value = strtol(arg, &end, 10);

    if (end == arg || *end != '\0' || value < 0 || value > UINT_MAX) {
        fprintf(stderr, "FAIL: bad %s '%s' (expected a card number)\n\n",
                what, arg);
        return false;
    }

    *out = static_cast<unsigned int>(value);

    return true;
}

static bool opt_pair(const char *arg, const char *what,
                            unsigned int *first, unsigned int *second)
{
    const char *comma    = strchr(arg, ',');
    char       *first_end = nullptr;
    char       *second_end  = nullptr;

    if (comma) {
        const long c = strtol(arg, &first_end, 10);
        const long d = strtol(comma + 1, &second_end, 10);

        if (first_end == comma && second_end != comma + 1 && *second_end == '\0' &&
            c >= 0 && c <= UINT_MAX && d >= 0 && d <= UINT_MAX) {
            *first  = static_cast<unsigned int>(c);
            *second = static_cast<unsigned int>(d);
            return true;
        }
    }

    fprintf(stderr, "FAIL: bad %s '%s' (expected A,B)\n\n", what, arg);

    return false;
}

static bool opt_format(const char *arg, pcm_format *out)
{
    char             *end   = nullptr;
    const long        value = strtol(arg, &end, 10);
    const FormatSpec *f     = nullptr;

    if (end != arg && *end == '\0')
        f = lookup_spec(static_cast<int>(value));

    if (!f) {
        fprintf(stderr, "FAIL: bad format '%s' (expected a SPEC from the "
                        "list)\n\n", arg);
        return false;
    }

    *out = f->pcm;

    return true;
}

ParseResult parse_args(int argc, char **argv, engine_config *config)
{
    static const struct optparse_long long_options[] = {
        { "virtual-card",  'V', OPTPARSE_REQUIRED },
        { "physical-card", 'P', OPTPARSE_REQUIRED },
        { "playback", 'o', OPTPARSE_REQUIRED },
        { "rate",     'r', OPTPARSE_REQUIRED },
        { "period",   'p', OPTPARSE_REQUIRED },
        { "periods",  'n', OPTPARSE_REQUIRED },
        { "format",   'f', OPTPARSE_REQUIRED },
        { "channels", 'c', OPTPARSE_REQUIRED },
        { "mixer-path", 'm', OPTPARSE_REQUIRED },
        { "mixer-xml",  'x', OPTPARSE_REQUIRED },
        { "help",     'h', OPTPARSE_NONE     },
        { nullptr,     0,  OPTPARSE_NONE     },
    };

    // Kept for -h, before the options change config
    const engine_config defaults = *config;

    if (!lookup_format(defaults.play_format)) {
        fprintf(stderr, "FAIL: default format is not one of the supported ones\n");
        return PARSE_ERROR;
    }

    (void)argc;

    struct optparse opts;
    optparse_init(&opts, argv);

    bool ok = true;
    int  c;

    while (ok && (c = optparse_long(&opts, long_options, nullptr)) != -1) {
        switch (c) {
        case 'V':
            ok = opt_card(opts.optarg, "virtual card", &config->virtual_card);
            break;
        case 'P':
            ok = opt_card(opts.optarg, "physical card", &config->physical_card);
            break;
        case 'o':
            ok = opt_pair(opts.optarg, "playback devices",
                          &config->play_virtual_device,
                          &config->play_physical_device);
            break;
        case 'r':
            ok = opt_uint(opts.optarg, "sample rate", &config->rate);
            break;
        case 'p':
            ok = opt_uint(opts.optarg, "period size",
                          &config->period_size);
            break;
        case 'n':
            ok = opt_uint(opts.optarg, "period count",
                          &config->period_count);
            break;
        case 'f':
            ok = opt_format(opts.optarg, &config->play_format);
            break;
        case 'c':
            ok = opt_uint(opts.optarg, "channel count",
                          &config->play_channels);
            break;
        case 'm':
            config->play_mixer_path = opts.optarg;
            break;
        case 'x':
            config->mixer_paths_xml = opts.optarg;
            break;
        case 'h':
            print_usage(argv[0], defaults);
            return PARSE_HELP;
        default:
            fprintf(stderr, "FAIL: %s\n\n", opts.errmsg);
            ok = false;
            break;
        }
    }

    const char *extra = ok ? optparse_arg(&opts) : nullptr;

    if (extra) {
        fprintf(stderr, "FAIL: unexpected argument '%s'\n\n", extra);
        ok = false;
    }

    if (!ok) {
        print_usage(argv[0], defaults);
        return PARSE_ERROR;
    }

    return PARSE_OK;
}
