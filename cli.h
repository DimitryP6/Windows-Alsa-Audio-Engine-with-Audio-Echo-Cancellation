#ifndef CLI_H
#define CLI_H


#include "audio_backend.h"
#include "karaoke_engine.h"


/**
 * A ParseResult represents how parsing the command line went:
 * PARSE_OK : run with the parsed settings.
 * PARSE_HELP : -h printed the usage, so exit successfully.
 * PARSE_ERROR : a bad option, so exit with a failure.
 */
enum ParseResult {
  PARSE_OK,
  PARSE_HELP,
  PARSE_ERROR
};


/**
 * Parses the command line into the engine configuration and the karaoke settings.
 * On entry both hold the defaults, and only what the command line sets changes.
 * @param argc is the number of arguments.
 * @param argv are the arguments.
 * @param cfg is the engine configuration.
 * @param settings are the karaoke settings.
 * @return a ParseResult of the parsing.
 */
ParseResult parse_args(int argc, char **argv, engine_config *cfg, KaraokeSettings *settings);


#endif // CLI_H
