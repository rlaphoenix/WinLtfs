/*
**  Copyright (C) 2026 rlaphoenix
**
**  This library is free software; you can redistribute it and/or modify it under the terms of
**  the GNU Lesser General Public License as published by the Free Software Foundation,
**  version 2.1 of the License.
**
**  This library is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
**  without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
**  See the GNU Lesser General Public License for more details.
*/

/*
 * Command-line parsing for the programs: short options (-d TAPE0, -dTAPE0, clustered flags
 * like -qf), long options (--device=TAPE0, --device TAPE0) and "--" to end the options.
 */

#ifndef __args_h__
#define __args_h__

#include <stdbool.h>

#include "engine/win_util.h"

#define LTFS_ARG_END      (-1) /* no arguments left */
#define LTFS_ARG_OPERAND  (-2) /* a non-option argument, in *value */
#define LTFS_ARG_INVALID  (-3) /* an unknown option, or one missing its value, in *value */

struct ltfs_arg {
	char short_name;       /* 0 for a long-only option */
	const char *long_name; /* NULL for a short-only option */
	bool has_value;
	int id;                /* what ltfs_args_next returns for this option; must be >= 0 */
};

struct ltfs_args {
	int argc;
	char **argv;
	int index;             /* next argument to look at; start at 1 */
	const char *cluster;   /* rest of a cluster of short options being read */
	bool operands_only;    /* "--" was seen */
};

/**
 * Read the next option or operand.
 * @param args Parser state, initialized as { argc, argv, 1 }.
 * @param table Recognized options, ending with an entry whose short and long names are both empty.
 * @param value Outputs the option's value, the operand, or the offending argument.
 * @return The option's id, LTFS_ARG_OPERAND, LTFS_ARG_INVALID or LTFS_ARG_END.
 */
LTFS_API int ltfs_args_next(struct ltfs_args *args, const struct ltfs_arg *table, const char **value);

#endif /* __args_h__ */
