#pragma once

// One source, two commands: `pgn` with its live screen (PGN CLI), and `pgn-headless` for a server, which only answers.
#ifdef PGN_HEADLESS_COMMAND
#define PGN_COMMAND "pgn-headless"
#else
#define PGN_COMMAND "pgn"
#endif
