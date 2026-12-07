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

#include <string.h>

#include "engine/args.h"

static bool _args_end(const struct ltfs_arg *a)
{
	return ! a->short_name && ! a->long_name;
}

/* Value of an option that takes one: the rest of its argument, or else the next argument */
static int _args_value(struct ltfs_args *args, const struct ltfs_arg *opt, const char *rest,
	const char *arg, const char **value)
{
	if (rest && *rest) {
		*value = rest;
		return opt->id;
	}
	if (args->index < args->argc) {
		*value = args->argv[args->index++];
		return opt->id;
	}
	*value = arg;
	return LTFS_ARG_INVALID;
}

int ltfs_args_next(struct ltfs_args *args, const struct ltfs_arg *table, const char **value)
{
	const struct ltfs_arg *opt;
	const char *arg, *eq;
	size_t len;

	*value = nullptr;

	/* Continue a cluster of short options such as -qf */
	if (args->cluster && *args->cluster) {
		char c = *args->cluster++;
		for (opt = table; ! _args_end(opt); ++opt) {
			if (opt->short_name == c) {
				if (! opt->has_value) {
					*value = nullptr;
					return opt->id;
				}
				arg = args->cluster;
				args->cluster = nullptr;
				return _args_value(args, opt, arg, args->argv[args->index - 1], value);
			}
		}
		*value = args->argv[args->index - 1];
		args->cluster = nullptr;
		return LTFS_ARG_INVALID;
	}
	args->cluster = nullptr;

	if (args->index >= args->argc)
		return LTFS_ARG_END;
	arg = args->argv[args->index++];

	if (args->operands_only || arg[0] != '-' || arg[1] == '\0') {
		*value = arg;
		return LTFS_ARG_OPERAND;
	}

	if (arg[1] == '-') {
		if (arg[2] == '\0') {
			args->operands_only = true;
			return ltfs_args_next(args, table, value);
		}
		eq = strchr(arg + 2, '=');
		len = eq ? (size_t)(eq - (arg + 2)) : strlen(arg + 2);
		for (opt = table; ! _args_end(opt); ++opt) {
			if (opt->long_name && strlen(opt->long_name) == len && ! strncmp(opt->long_name, arg + 2, len)) {
				if (opt->has_value)
					return _args_value(args, opt, eq ? eq + 1 : nullptr, arg, value);
				if (eq)
					break;
				return opt->id;
			}
		}
		*value = arg;
		return LTFS_ARG_INVALID;
	}

	args->cluster = arg + 1;
	return ltfs_args_next(args, table, value);
}
