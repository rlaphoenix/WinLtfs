/*
 *************************************************************************************
 *
 *  unltfs.c - "unformat" an LTFS volume
 *
 *  Licensed Materials - Property of HPE
 *  
 *  (C) Copyright 2015, 2016 Hewlett Packard Enterprise Development LP
 *
 * Portions copyrighted by OSR provided to Hewlett Packard under
 * license.
 *
 *************************************************************************************
 *
 * Copyright (C) 2012 OSR Open Systems Resources, Inc.
 * 
 ************************************************************************************* 
 */

#include "engine/win_util.h"
 
#include "engine/ltfs.h"
#include "engine/args.h"
#include "engine/config_file.h"
#include "engine/pathname.h"
#include "engine/plugin.h"
#include "engine/tape.h"


struct other_format_opts {
    struct config_file *config; /* Configuration data read from the global LTFS config file */
    char *devname;              /* Device to unformat                                       */
    char *backend_path;         /* Path to backend shared library                           */
    bool quiet;                 /* Quiet mode indicator                                     */
    bool trace;                 /* Debug mode indicator                                     */
    bool fulltrace;             /* Full trace mode indicator                                */
    bool noask;                 /* Don't bother asking before starting to write             */
    bool eject;                 /* Eject on successful completion                           */
};

/* Forward declarations */
int unformat_tape(struct other_format_opts *opt);
static int _unltfs_validate_options(struct other_format_opts *opt);

/* Command line options */
static const struct ltfs_arg options[] = {
	{ 'i', "config",    true,  'i' },
	{ 'b', "backend",   true,  'b' },
	{ 'd', "device",    true,  'd' },
	{ 'e', "eject",     false, 'e' },
	{ 'q', "quiet",     false, 'q' },
	{ 't', "trace",     false, 't' },
	{ 'x', "fulltrace", false, 'x' },
	{ 'y', "justdoit",  false, 'y' },
	{ 'h', "help",      false, 'h' },
	{ 0 }
};

static void show_usage(char *appname, struct config_file *config)
{
	struct libltfs_plugin backend;
	const char *default_backend;
	char *devname = nullptr;

	default_backend = config_file_get_default_plugin("driver", config);
	if (default_backend && plugin_load(&backend, "driver", default_backend) == 0) {
		devname = _strdup(ltfs_default_device_name(backend.ops));
		plugin_unload(&backend);
	}

	if (! devname)
		devname = _strdup("<devname>");

	fprintf(stderr, "\n");
	fprintf(stderr, "Usage: %s <options>\n", appname);

	fprintf(stderr, "\nwhere:\n");
	fprintf(stderr, "\t-d, --device=<name> specifies the tape drive to use\n");
	fprintf(stderr, "\t-y, --justdoit      omits normal verification steps, reformats without further prompting\n");
	fprintf(stderr, "\t-e, --eject         eject tape after operation completes successfully\n");
	fprintf(stderr, "\t-q, --quiet         suppresses all progress output\n");
	fprintf(stderr, "\t-t, --trace         displays detailed progress\n");
	fprintf(stderr, "\t-h, --help          shows this help\n");
	fprintf(stderr, "\t-i, --config=<file> overrides the default config file\n");
	fprintf(stderr, "\t-b, --backend       specifies a different tape backend subsystem\n");
	fprintf(stderr, "\t-x, --fulltrace     displays debug information (verbose)\n");
	
	fprintf(stderr, "\n");
	free(devname);
}


int main(int argc, char **argv)
{
	struct other_format_opts opt;
	int ret, log_level, c;
	char cmd_input = 0;
	const char *config_file = nullptr, *optarg;
	void *message_handle;
	struct ltfs_args args;


	/* Start up libltfs with the default logging level. */
	ret = ltfs_init(LTFS_INFO, true, false);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "10000E", ret);
		return 1;
	}

	/* Register messages with libltfs */
	ret = ltfsprintf_load_plugin(GetModuleHandleW(nullptr), &message_handle);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "10012E", ret);
		return 1;
	}

	/* Set up empty format options and load the configuration file. */
	memset(&opt, 0, sizeof(struct other_format_opts));
	opt.quiet = false;
	opt.noask = false;
	opt.eject = false;

	/* Check for a config file path given on the command line */
	args = (struct ltfs_args){ .argc = argc, .argv = argv, .index = 1 };
	while ((c = ltfs_args_next(&args, options, &optarg)) != LTFS_ARG_END)
		if (c == 'i')
			config_file = optarg;

	/* Load configuration file */
	ret = config_file_load(config_file, &opt.config);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "10008E", ret);
		return 1;
	}

	/* Parse all command line arguments */
	args = (struct ltfs_args){ .argc = argc, .argv = argv, .index = 1 };
	while ((c = ltfs_args_next(&args, options, &optarg)) != LTFS_ARG_END) {
		switch (c) {
		case 'i':
			break;
		case 'e':
			opt.eject = true;
			break;
		case 'b':
			free(opt.backend_path);
			opt.backend_path = _strdup(optarg);
			break;
		case 'd':
			opt.devname = _strdup(optarg);
			break;
		case 'q':
			opt.quiet = true;
			break;
		case 't':
			opt.trace = true;
			break;
		case 'x':
			opt.fulltrace = true;
			break;
		case 'y':
			opt.noask = true;
			break;
		case 'h':
			show_usage(argv[0], opt.config);
			return 0;
		default:
			if (c == LTFS_ARG_INVALID)
				ltfsmsg(LTFS_ERR, "9010E", optarg);
			show_usage(argv[0], opt.config);
			return 1;
		}
	}

	/* Pick up default backend if one wasn't specified before */
	if (! opt.backend_path) {
		const char *default_backend = config_file_get_default_plugin("driver", opt.config);
		if (! default_backend) {
			ltfsmsg(LTFS_ERR, "10009E");
			return 1;
		}
		opt.backend_path = _strdup(default_backend);
	}

	/* Set the logging level */
	if (opt.quiet && (opt.trace || opt.fulltrace)) {
		ltfsmsg(LTFS_ERR, "9012E");
		show_usage(argv[0], opt.config);
		return 1;
	} else if (opt.quiet)
		log_level = LTFS_WARN;
	else if (opt.trace)
		log_level = LTFS_DEBUG;
	else
		log_level = LTFS_INFO;
	if (opt.fulltrace)
		log_level = LTFS_TRACE;
	ltfs_set_log_level(log_level);

	ltfsmsg(LTFS_INFO, "15059I", LTFS_VENDOR_NAME SOFTWARE_PRODUCT_NAME, PACKAGE_VERSION);
	ltfsmsg(LTFS_INFO, "15495I");

	if (_unltfs_validate_options(&opt)) {
		ltfsmsg(LTFS_ERR, "15002E");
		show_usage(argv[0], opt.config);
		return 1;
	}

	ret = ltfs_fs_init();
	if (ret)
		return MKLTFS_OPERATIONAL_ERROR;

	/* Statutory Warning before format/unformat */
	if (! opt.noask && !opt.quiet) {

		ltfsmsg(LTFS_INFO, "15492I");

		fflush(stdin);
		/* EOF (no console input) answers no */
		if (scanf_s("%c", &cmd_input, 1) != 1)
			cmd_input = 0;
		for (int ch = (unsigned char)cmd_input; ch != EOF && ch != '\n'; ch = getchar())
			;

		switch (cmd_input) {
			case 'Y':
			case 'y':
				opt.noask = true;
				break;
			default:
				ltfsmsg(LTFS_INFO, "15493I");
				ret = 1;
				goto out_close;
		}
	}
	ret = unformat_tape(&opt);

out_close:
	free(opt.backend_path);
	free(opt.devname);
	config_file_free(opt.config);
	ltfsprintf_unload_plugin(message_handle);
	ltfs_finish();
	return ret;
}

int unformat_tape(struct other_format_opts *opt)
{
	int ret;
	struct libltfs_plugin backend;
	struct ltfs_volume *newvol;
	

	ret = ltfs_volume_alloc("mkltfs", &newvol);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "15001E");
		return 1;
	}

	/* load the backend, open the tape device, and load a tape */
	ltfsmsg(LTFS_DEBUG, "15006D");
	ret = plugin_load(&backend, "driver", opt->backend_path);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "15008E", opt->backend_path);
		return 1;
	}
	ret = ltfs_device_open(opt->devname, backend.ops, newvol);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "15009E", opt->devname, ret);
		ret = -ENODEV;
		goto out_unload_backend;
	}
	ret = ltfs_setup_device(newvol);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "15044E");
		goto out_close;
	}
	ltfsmsg(LTFS_DEBUG, "15007D");

	/* Make sure there's a tape loaded: */
	ret = tape_load_tape(newvol->device, newvol->kmi_handle);
	if (ret < 0) {
		if (ret == -LTFS_UNSUPPORTED_MEDIUM)
			ltfsmsg(LTFS_ERR, "11299E");
		else
			ltfsmsg(LTFS_ERR, "11093E", ret);
		goto out_close;
	}

	/* Make sure it's not logically write protected i.e. incompatible medium*/
	ret = tape_logically_read_only(newvol->device);
	if (ret == -LTFS_LOGICAL_WRITE_PROTECT) {
		ltfsmsg(LTFS_ERR, "11330E");
		goto out_close;
	}

	/* Make sure it's not Write-Protected: */
	ret = tape_read_only(newvol->device, 0);
	if (ret == -LTFS_WRITE_PROTECT) {
		ltfsmsg(LTFS_ERR, "11095E");
		goto out_close;
	}

	/* Donot unformat if tape is already unformated */
	if (! opt->noask) {
		ret = tape_check_unformat_ok(newvol->device);
		if (ret < 0) {
			ltfsmsg(LTFS_ERR, "15494E");
			ret = 1;
			goto out_close;
		}
	}

	if (! opt->quiet) {
		ltfsmsg(LTFS_INFO, "15064I", opt->devname);
	}

	/* Here we go: do the deed: */
	if (! opt->quiet) {
		ltfsmsg(LTFS_INFO, "15065I");
	}

	/* Get mam attributes to be used to get info about archive manager tape */
	ret = tape_get_MAM_AMVALattributes(newvol->device,
								 ltfs_part_id2num(newvol->label->partid_ip, newvol),
								 opt->quiet,
								 &newvol->mam_attr);

	/* Let us check if Archive Manager tape and return failure */
	ret = ltfs_get_archivemanager_media(newvol);
	if (ret) {
		ltfsmsg(LTFS_ERR, "15489E");
		goto out_close;
	}

	ret = tape_unformat (newvol->device);

	/* If it worked, and we're configured to eject afterwards, this is a good time to do it: */
	if ((ret == 0) && (opt->eject == true)) {
		ret = tape_unload_tape (newvol->device);
	}

	/* close the tape device and unload the backend */
	ltfsmsg(LTFS_DEBUG, "15020D");

	out_close:
	ltfs_device_close(newvol);

	out_unload_backend:
	plugin_unload(&backend);

	ltfs_volume_free (&newvol);

	if (ret < 0) {
		if (ret == -EROFS) {
			ltfsmsg(LTFS_ERR, "15063E");
			return 3;

		} else if (ret == -ENODEV) {
			ltfsmsg(LTFS_ERR, "15499E");
			return 4;

		} else {
			ltfsmsg(LTFS_ERR, "15498E");
			return 1;
		}

	} else if (ret == 1) {
		ltfsmsg(LTFS_INFO, "15493I");
		return 2;

	} else {
		ltfsmsg(LTFS_INFO, "15497I");
		return 0;
	}
}

static int _unltfs_validate_options(struct other_format_opts *opt)
{
	ltfsmsg(LTFS_DEBUG, "15025D");

	if (!opt->devname) {
		ltfsmsg(LTFS_ERR, "15026E", "-d");
		return 1;
	}

	ltfsmsg(LTFS_DEBUG, "15037D");
	return 0;
}
