// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sdkconfig.h"
#include <stdio.h>

// Compile the detailed reports out of the normal console. Keep format
// checking and references to diagnostic-only fields in both configurations.
#ifdef CONFIG_CHIPCELL_VERBOSE
#define CELL_VERBOSE 1
#else
#define CELL_VERBOSE 0
#endif
#define CELL_DETAIL(...) do { if (CELL_VERBOSE) printf(__VA_ARGS__); } while (0)
