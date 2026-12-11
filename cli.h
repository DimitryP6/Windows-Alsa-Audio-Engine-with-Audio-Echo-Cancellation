#ifndef CLI_H
#define CLI_H

#include "engine.h"

enum ParseResult {
    PARSE_OK,
    PARSE_HELP,
    PARSE_ERROR
};

// Changes config from the command line; on entry it holds the defaults
ParseResult parse_args(int argc, char **argv, engine_config *config);

#endif
