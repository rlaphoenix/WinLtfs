/*
**  Copyright IBM Corp. 2010, 2014
**  (C) Copyright 2015, 2016 Hewlett Packard Enterprise Development LP
**  Copyright (C) 2012 OSR Open Systems Resources, Inc.
**  Copyright (C) 2026 rlaphoenix
**
**  This program is free software; you can redistribute it and/or modify it under the terms of
**  the GNU Lesser General Public License as published by the Free Software Foundation,
**  version 2.1 of the License.
**
**  This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
**  without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
**  See the GNU Lesser General Public License for more details.
*/

/* ltfs.exe: mount an LTFS cartridge as a Windows drive until Ctrl+C, logoff or shutdown. */

#include "ltfs/ltfs.h"
#include "engine/args.h"
#include "engine/errormap.h"
#include "engine/ltfs_fsops.h"
#include "engine/tape.h"
#include "engine/tape_ops.h"

static const struct ltfs_arg arguments[] = {
	{ 'o', nullptr,            true,  'o' },
	{ 'a', "advanced-help", false, 'a' },
	{ 'h', "help",          false, 'h' },
	{ 'V', "version",       false, 'V' },
	{ 'd', "debug",         false, 'd' },
	{ 'f', "foreground",    false, 'f' }, /* always the case; accepted for older command lines */
	{ 0 }
};

/* Options of FUSE mounts that mean nothing for a Windows volume */
static const char *ignored_options[] = {
	"allow_other", "noallow_other", "umask", "fmask", "dmask", "uid", "gid", nullptr
};

static void usage(const char *prog, struct mount *m, bool advanced)
{
	struct libltfs_plugin backend;
	const char *driver = config_file_get_default_plugin("driver", m->config);
	const char *device = nullptr;

	if (plugin_load(&backend, "driver", driver) == 0)
		device = ltfs_default_device_name(backend.ops);

	ltfsresult("14400I", prog);                       /* usage: %s <mountpoint> [options] */
	fprintf(stderr, "\n");
	ltfsresult("14401I");                             /* LTFS options: */
	if (device)
		ltfsresult("14402I", device);                 /* -o devname=<dev> */
	else
		ltfsresult("14403I");
	ltfsresult("14469I");                             /* -o ro */
	ltfsresult("14404I", "%ProgramData%\\WinLtfs");  /* -o work_directory=<dir> */
	ltfsresult("14405I");                             /* -o trace */
	ltfsresult("14425I");                             /* -o eject */
	ltfsresult("14427I", LONG_MAX / 60);              /* -o sync_type=<type> */
	ltfsresult("14443I");                             /* -o force_mount_no_eod */
	ltfsresult("14437I");                             /* -o rollback_mount=<gen> */
	ltfsresult("14448I");                             /* -o release_device */
	ltfsresult("14449I");                             /* -o device_list */
	ltfsresult("14461I");                             /* -o symlink_type=<type> */
	ltfsresult("14406I");                             /* -a */
	ltfsresult("14407I");                             /* -V, --version */
	ltfsresult("14408I");                             /* -h, --help */
	if (advanced) {
		ltfsresult("14413I", config_file_default_path()); /* -o config_file=<file> */
		ltfsresult("14414I");                         /* -o atime */
		ltfsresult("14440I");                         /* -o noatime */
		ltfsresult("14415I", driver);                 /* -o tape_backend=<name> */
		ltfsresult("14416I", config_file_get_default_plugin("iosched", m->config));
		ltfsresult("14455I", config_file_get_default_plugin("kmi", m->config));
		ltfsresult("14420I", LTFS_MIN_CACHE_SIZE_DEFAULT);
		ltfsresult("14421I", LTFS_MAX_CACHE_SIZE_DEFAULT);
		ltfsresult("14422I");                         /* -o rules=<rules> */
		ltfsresult("14423I");                         /* -o quiet */
		ltfsresult("14467I");                         /* -o syslogtrace */
		ltfsresult("14424I");                         /* -o fulltrace */
		ltfsresult("14441I", LTFS_INFO);              /* -o verbose=<num> */
		ltfsresult("14439I");                         /* -o noeject */
		ltfsresult("14456I");                         /* -o nocapture_index */
		ltfsresult("14490I");                         /* -o request_trace */
		ltfsresult("14491I");                         /* -o request_profiler */
		ltfsresult("14463I");                         /* -o scsi_append_only_mode=<on|off> */
		ltfsresult("14470I");                         /* -d, --debug */
		fprintf(stderr, "\n");
		plugin_usage(prog, "driver");
		plugin_usage(prog, "kmi");
	}
	fprintf(stderr, "\n");
}

static int parse_sync(struct mount *m, const char *value)
{
	char *type, *at, *end;
	long minutes;

	m->sync_type = LTFS_SYNC_TIME;
	m->sync_time = LTFS_SYNC_PERIOD_DEFAULT;
	if (! value)
		return 0;

	type = _strdup(value);
	if (! type)
		return -1;
	at = strchr(type, '@');
	if (at)
		*at++ = '\0';

	if (! _stricmp(type, "close"))
		m->sync_type = LTFS_SYNC_CLOSE;
	else if (! _stricmp(type, "unmount"))
		m->sync_type = LTFS_SYNC_UNMOUNT;
	else if (_stricmp(type, "time")) {
		ltfsmsg(LTFS_ERR, "14061E", type);
		free(type);
		return -1;
	} else if (at && *at) {
		errno = 0;
		minutes = strtol(at, &end, 10);
		if (end == at || *end) {
			ltfsmsg(LTFS_ERR, "14060E", at);
			free(type);
			return -1;
		}
		if (errno == ERANGE || minutes > LONG_MAX / 60) {
			ltfsmsg(LTFS_ERR, "14068E", minutes);
			free(type);
			return -1;
		}
		if (minutes <= 0) {
			ltfsmsg(LTFS_ERR, "14062E");
			free(type);
			return -1;
		}
		m->sync_time = minutes * 60;
	}
	free(type);
	return 0;
}

static bool parse_pool(const char *value, size_t *out, size_t fallback, const char *error)
{
	char *end;

	*out = fallback;
	if (! value)
		return true;
	*out = (size_t)strtoull(value, &end, 10);
	if (! *value || *end || *out == 0) {
		ltfsmsg(LTFS_ERR, error);
		return false;
	}
	return true;
}

/* Log level from quiet, trace, fulltrace, syslogtrace and verbose=N: the last one given wins */
static void apply_verbosity(struct ltfs_options *opts)
{
	int verbose = LTFS_INFO;
	size_t i;

	for (i = 0; i < opts->count; ++i) {
		const char *o = opts->items[i];
		if (! strcmp(o, "quiet"))
			verbose = LTFS_WARN;
		else if (! strcmp(o, "trace"))
			verbose = LTFS_DEBUG;
		else if (! strcmp(o, "syslogtrace"))
			verbose = LTFS_DEBUG * 100 + LTFS_DEBUG;
		else if (! strcmp(o, "fulltrace"))
			verbose = LTFS_TRACE;
		else if (! strncmp(o, "verbose=", 8))
			verbose = atoi(o + 8);
		else
			continue;
		opts->used[i] = true;
	}
	if (verbose > 100)
		ltfs_set_syslog_level(verbose / 100);
	ltfs_set_log_level(verbose % 100);
}

/* The command line for the log, with data keys masked */
static void log_command_line(int argc, char **argv)
{
	size_t len = 1;
	char *line, *p;
	int i;

	for (i = 0; i < argc; ++i)
		len += strlen(argv[i]) + 1;
	line = calloc(1, len);
	if (! line)
		return;
	for (i = 0; i < argc; ++i) {
		if (i)
			strcat_s(line, len, " ");
		strcat_s(line, len, argv[i]);
	}
	for (p = line; (p = strstr(p, "kmi_dk")); ) {
		p += strlen("kmi_dk");
		if (! strncmp(p, "_for_format", strlen("_for_format")))
			p += strlen("_for_format");
		if (*p != '=')
			continue;
		for (++p; *p && *p != ',' && *p != ' '; ++p)
			*p = '*';
	}
	ltfsmsg(LTFS_INFO, "14104I", line);
	free(line);
}

static int read_options(struct mount *m)
{
	const char *value, **ignored;

	m->devname = ltfs_options_get(&m->opts, "devname");
	m->work_directory = ltfs_options_get(&m->opts, "work_directory");
	m->tape_backend = ltfs_options_get(&m->opts, "tape_backend");
	m->iosched_backend = ltfs_options_get(&m->opts, "iosched_backend");
	m->kmi_backend = ltfs_options_get(&m->opts, "kmi_backend");
	m->index_rules = ltfs_options_get(&m->opts, "rules");
	m->atime = ltfs_options_flag(&m->opts, "atime", "noatime", false);
	m->eject = ltfs_options_flag(&m->opts, "eject", "noeject", false);
	m->capture_index = ltfs_options_flag(&m->opts, "capture_index", "nocapture_index", true);
	m->skip_eod_check = ltfs_options_get(&m->opts, "force_mount_no_eod") != nullptr;
	m->request_profiler = ltfs_options_get(&m->opts, "request_profiler") != nullptr;
	/* The request profiler streams from the in-memory request trace */
	m->request_trace = m->request_profiler || ltfs_options_get(&m->opts, "request_trace");
	m->readonly = ltfs_options_get(&m->opts, "ro") != nullptr;

	for (ignored = ignored_options; *ignored; ++ignored)
		if (ltfs_options_get(&m->opts, *ignored))
			ltfsmsg(LTFS_WARN, "14119W", *ignored);

	if (parse_sync(m, ltfs_options_get(&m->opts, "sync_type")) < 0)
		return -1;
	if (! parse_pool(ltfs_options_get(&m->opts, "min_pool_size"), &m->min_pool_size,
			LTFS_MIN_CACHE_SIZE_DEFAULT, "14109E") ||
		! parse_pool(ltfs_options_get(&m->opts, "max_pool_size"), &m->max_pool_size,
			LTFS_MAX_CACHE_SIZE_DEFAULT, "14110E"))
		return -1;
	if (m->min_pool_size > m->max_pool_size) {
		ltfsmsg(LTFS_ERR, "14003E", (int)m->min_pool_size, (int)m->max_pool_size);
		return -1;
	}

	value = ltfs_options_get(&m->opts, "rollback_mount");
	if (value) {
		char *end;
		m->rollback_gen = strtoul(value, &end, 0);
		if (*end || m->rollback_gen == 0) {
			ltfsmsg(LTFS_ERR, "14091E", value);
			return -1;
		}
	}

	value = ltfs_options_get(&m->opts, "scsi_append_only_mode");
	if (value) {
		if (! _stricmp(value, "on"))
			m->append_only_mode = true;
		else if (_stricmp(value, "off")) {
			ltfsmsg(LTFS_ERR, "14115E", value);
			return -1;
		}
	}

	/* "live" strips the mount point that Linux/macOS LTFS records in absolute link targets */
	value = ltfs_options_get(&m->opts, "symlink_type");
	if (value) {
		if (! _stricmp(value, "live"))
			m->livelink = true;
		else if (_stricmp(value, "posix")) {
			ltfsmsg(LTFS_ERR, "14093E", value);
			return -1;
		}
		ltfsmsg(LTFS_INFO, "14092I", value);
	}

	/* Defaults from the configuration file, then the built-in ones */
	if (! m->tape_backend)
		m->tape_backend = config_file_get_default_plugin("driver", m->config);
	if (! m->iosched_backend)
		m->iosched_backend = config_file_get_default_plugin("iosched", m->config);
	if (! m->kmi_backend)
		m->kmi_backend = config_file_get_default_plugin("kmi", m->config);
	if (m->iosched_backend && ! strcmp(m->iosched_backend, "none"))
		m->iosched_backend = nullptr;
	if (m->kmi_backend && ! strcmp(m->kmi_backend, "none"))
		m->kmi_backend = nullptr;
	return 0;
}

/*
 * Stopping. Ctrl+C, Ctrl+Break and closing the console ask for an unmount. Windows sends logoff
 * and shutdown to top-level windows rather than console handlers once user32 is loaded, so a
 * hidden window catches those, holds shutdown with a reason while the index is written, and lets
 * it continue once the process exits. A forced shutdown can still cut it short.
 */
static HANDLE stop_event, done_event;

static BOOL WINAPI console_ctrl(DWORD type)
{
	SetEvent(stop_event);
	/* Closing the console ends the process when this returns: hold it until unmounted */
	if (type == CTRL_CLOSE_EVENT || type == CTRL_LOGOFF_EVENT || type == CTRL_SHUTDOWN_EVENT)
		WaitForSingleObject(done_event, INFINITE);
	return TRUE;
}

static LRESULT CALLBACK shutdown_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg == WM_QUERYENDSESSION) {
		ShutdownBlockReasonCreate(hwnd, L"Writing the LTFS index to tape. Shutting down now can lose data on the tape.");
		SetEvent(stop_event);
		return FALSE;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI shutdown_watch([[maybe_unused]] LPVOID unused)
{
	WNDCLASSW wc = { .lpfnWndProc = shutdown_wndproc, .lpszClassName = L"WinLtfsShutdownWatch" };
	MSG msg;

	wc.hInstance = GetModuleHandleW(nullptr);
	RegisterClassW(&wc);
	if (! CreateWindowExW(0, wc.lpszClassName, L"WinLtfs", 0, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr))
		return 1;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0)
		DispatchMessageW(&msg);
	return 0;
}

/* -o device_list: the tape drives the backend finds, one line each */
static int list_devices(struct mount *m)
{
	struct tc_drive_info drives[16];
	const struct tape_ops *ops = m->driver_plugin.ops;
	int count = ops->get_device_list(drives, ARRAYSIZE(drives));

	if (count < 0)
		return 1;
	ltfsmsg(LTFS_INFO, "17073I", count);
	for (int i = 0; i < count && i < (int)ARRAYSIZE(drives); ++i)
		ltfsmsg(LTFS_INFO, "17074I", drives[i].name, drives[i].vendor, drives[i].model,
			drives[i].revision, drives[i].serial_number, drives[i].bus);
	return 0;
}

/* -o release_device: unload any cartridge, clear the medium lock and the reservation (after a
 * crashed mount, for example), then exit without mounting */
static int release_device(struct mount *m)
{
	int ret;

	if (ltfs_volume_alloc("ltfs", &m->vol) < 0) {
		ltfsmsg(LTFS_ERR, "14011E");
		return 1;
	}
	ret = ltfs_device_open(m->devname, m->driver_plugin.ops, m->vol);
	if (ret < 0)
		ltfsmsg(LTFS_ERR, "10004E", m->devname);
	else {
		ltfs_release_medium(m->vol);
		ltfs_device_close(m->vol);
		ltfsmsg(LTFS_INFO, "14495I", m->devname);
	}
	ltfs_volume_free(&m->vol);
	return ret < 0 ? 1 : 0;
}

static int run(struct mount *m)
{
	wchar_t *point;
	char letter[3];
	NTSTATUS status;
	int ret;

	/* The WinFsp DLL is found through its installation, not next to this program */
	status = FspLoad(nullptr);
	if (! NT_SUCCESS(status)) {
		ltfsmsg(LTFS_ERR, "14120E");
		return 1;
	}

	ret = volume_mount(m);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "14013E", ret);
		return 1;
	}

	status = fs_create(m);
	if (! NT_SUCCESS(status)) {
		ltfsmsg(LTFS_ERR, "14121E", m->mountpoint, (unsigned long)status);
		volume_unmount(m);
		return 1;
	}

	/* Absolute link targets are stored with the drive letter, as Linux/macOS LTFS store the
	 * mount point: "T:/dir/file" */
	if (m->drive_letter) {
		letter[0] = (char)m->drive_letter;
		letter[1] = ':';
		letter[2] = '\0';
		m->vol->mountpoint = _strdup(letter);
		m->vol->mountpoint_len = m->vol->mountpoint ? 2 : 0;
	}
	explorer_present(m);

	point = FspFileSystemMountPoint(m->fs);
	{
		char *where = wide_to_utf8(point);
		ltfsmsg(LTFS_INFO, "14029I", where ? where : "?");
		free(where);
	}

	WaitForSingleObject(stop_event, INFINITE);
	ltfsmsg(LTFS_INFO, "14122I");

	explorer_forget(m);
	fs_delete(m);
	volume_unmount(m);
	return 0;
}

int main(int argc, char **argv)
{
	struct mount m = { 0 };
	struct ltfs_options cmdline = { 0 };
	struct ltfs_args args = { .argc = argc, .argv = argv, .index = 1 };
	const char *value, *config_path;
	char **config_options;
	bool help = false, advanced = false;
	void *messages;
	int c, ret = 1;
	size_t i;

	if (ltfs_init(LTFS_INFO, true, true) < 0)
		return 1;
	if (ltfsprintf_load_plugin(GetModuleHandleW(nullptr), &messages) < 0) {
		ltfsmsg(LTFS_ERR, "10012E", -1);
		return 1;
	}

	while ((c = ltfs_args_next(&args, arguments, &value)) != LTFS_ARG_END) {
		switch (c) {
		case LTFS_ARG_OPERAND:
			if (m.mountpoint) {
				ltfsmsg(LTFS_ERR, "9010E", value);
				return 1;
			}
			m.mountpoint = value;
			break;
		case 'o':
			if (ltfs_options_add(&cmdline, value) < 0)
				return 1;
			break;
		case 'a':
			advanced = true;
			/* fall through */
		case 'h':
			help = true;
			break;
		case 'V':
			ltfsresult("14464I", LTFS_VENDOR_NAME SOFTWARE_PRODUCT_NAME, PACKAGE_VERSION);
			ltfsresult("14058I", "LTFS Format Specification", LTFS_INDEX_VERSION_STR);
			return 0;
		case 'd':
			m.debug = true;
			break;
		case 'f':
			break;
		default:
			ltfsmsg(LTFS_ERR, "9010E", value);
			return 1;
		}
	}

	/* Options from the configuration file ("option single-drive <option>") come first, so the
	 * command line overrides them */
	config_path = ltfs_options_get(&cmdline, "config_file");
	if (config_file_load(config_path, &m.config) < 0) {
		ltfsmsg(LTFS_ERR, "10008E", -1);
		return 1;
	}
	config_options = config_file_get_options("single-drive", m.config);
	if (! config_options)
		return 1;
	for (char **opt = config_options; *opt; ++opt)
		ltfs_options_add(&m.opts, *opt);
	for (char **opt = config_options; *opt; ++opt)
		free(*opt);
	free(config_options);
	for (i = 0; i < cmdline.count; ++i)
		ltfs_options_add(&m.opts, cmdline.items[i]);
	ltfs_options_free(&cmdline);
	ltfs_options_get(&m.opts, "config_file");

	if (help) {
		usage(argv[0], &m, advanced);
		return 0;
	}

	apply_verbosity(&m.opts);
	ltfsmsg(LTFS_INFO, "14000I", LTFS_VENDOR_NAME SOFTWARE_PRODUCT_NAME, PACKAGE_VERSION, ltfs_log_level);
	ltfsmsg(LTFS_INFO, "14058I", "LTFS Format Specification", LTFS_INDEX_VERSION_STR);
	log_command_line(argc, argv);
	show_runtime_system_info();

	if (read_options(&m) < 0)
		goto out;
	if (m.sync_type == LTFS_SYNC_TIME)
		ltfsmsg(LTFS_INFO, "14063I", "time", m.sync_time);
	else
		ltfsmsg(LTFS_INFO, "14064I", m.sync_type == LTFS_SYNC_CLOSE ? "close" : "unmount");

	if (plugin_load(&m.driver_plugin, "driver", m.tape_backend) < 0) {
		ltfsmsg(LTFS_ERR, "14054E", -1);
		goto out;
	}
	if (! m.devname) {
		m.devname = ltfs_default_device_name(m.driver_plugin.ops);
		if (! m.devname) {
			ltfsmsg(LTFS_ERR, "14009E", m.tape_backend);
			goto out;
		}
	}

	if (ltfs_options_get(&m.opts, "device_list")) {
		ret = list_devices(&m);
		goto out;
	}
	if (ltfs_options_get(&m.opts, "release_device")) {
		ret = release_device(&m);
		goto out;
	}

	if (! m.mountpoint) {
		ltfsmsg(LTFS_ERR, "14200E");
		usage(argv[0], &m, false);
		goto out;
	}
	/* A bare letter means that drive */
	if (isalpha((unsigned char)m.mountpoint[0]) && ! m.mountpoint[1]) {
		static char drive[3];
		drive[0] = m.mountpoint[0];
		drive[1] = ':';
		m.mountpoint = drive;
	}

	if (m.iosched_backend && plugin_load(&m.iosched_plugin, "iosched", m.iosched_backend) < 0) {
		ltfsmsg(LTFS_ERR, "14055E", -1);
		goto out;
	}
	if (m.kmi_backend && plugin_load(&m.kmi_plugin, "kmi", m.kmi_backend) < 0) {
		ltfsmsg(LTFS_ERR, "14057E", -1);
		goto out;
	}

	/* The work directory holds index backups and traces */
	if (! m.work_directory) {
		static char work[MAX_PATH * 3];
		strcpy_s(work, sizeof(work), config_file_default_path());
		*strrchr(work, '\\') = '\0';
		m.work_directory = work;
	}
	if (mkdir_p(m.work_directory) < 0)
		ltfsmsg(LTFS_WARN, "14004E", -1);

	if (ltfs_fs_init() < 0)
		goto out;

	stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	done_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	m.stop = stop_event;
	SetConsoleCtrlHandler(console_ctrl, TRUE);
	CloseHandle(CreateThread(nullptr, 0, shutdown_watch, nullptr, 0, nullptr));

	ret = run(&m);
	SetEvent(done_event);

out:
	plugin_unload(&m.iosched_plugin);
	plugin_unload(&m.kmi_plugin);
	plugin_unload(&m.driver_plugin);
	ltfs_options_free(&m.opts);
	config_file_free(m.config);
	ltfsprintf_unload_plugin(messages);
	ltfs_finish();
	return ret;
}
