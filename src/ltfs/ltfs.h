/*
**  Copyright IBM Corp. 2010, 2014
**  (C) Copyright 2015 - 2017 Hewlett Packard Enterprise Development LP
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

/* ltfs.exe: mounts an LTFS volume as a Windows drive through WinFsp. */

#ifndef __ltfs_mount_h__
#define __ltfs_mount_h__

#include "engine/ltfs.h"
#include "engine/options.h"
#include "engine/plugin.h"
#include "engine/config_file.h"

/* WIN32_LEAN_AND_MEAN leaves out the PNTSTATUS that winfsp.h uses */
#include <bcrypt.h>
#include <winfsp/winfsp.h>

/* Everything about one mount */
struct mount {
	/* Settings, from the command line and the configuration file */
	struct ltfs_options opts;       /**< -o options, for this program and the backends */
	struct config_file *config;
	const char *devname;
	const char *mountpoint;         /**< As given: "T:", "*", "\\.\T:" or a directory */
	const char *work_directory;
	const char *tape_backend;
	const char *iosched_backend;    /**< NULL for none */
	const char *kmi_backend;        /**< NULL for none */
	const char *index_rules;
	ltfs_sync_type_t sync_type;
	long sync_time;                 /**< Seconds between index syncs, for LTFS_SYNC_TIME */
	size_t min_pool_size, max_pool_size;
	unsigned int rollback_gen;
	bool atime, eject, skip_eod_check, capture_index, request_trace, request_profiler;
	bool livelink, append_only_mode, readonly, debug;

	struct libltfs_plugin driver_plugin, iosched_plugin, kmi_plugin;

	/* The mounted volume */
	struct ltfs_volume *vol;
	bool vol_readonly;              /**< Mounted read-only (asked for, or the medium demands it) */
	FSP_FILE_SYSTEM *fs;
	PSECURITY_DESCRIPTOR security;  /**< The one security descriptor every file reports */
	ULONG security_size;
	wchar_t drive_letter;           /**< Drive letter of the mount, or 0 for a directory mount */
	HANDLE stop;                    /**< Signaled to unmount */
};

/* fs.c */
NTSTATUS fs_create(struct mount *m);
void fs_delete(struct mount *m);

/* volume.c: bringing the tape volume up and down */
int volume_mount(struct mount *m);
void volume_unmount(struct mount *m);
void explorer_present(struct mount *m);
void explorer_forget(struct mount *m);

/* control.c: DeviceIoControl and extended attribute access to LTFS attributes */
NTSTATUS control_ioctl(struct mount *m, const char *path, UINT32 code, PVOID in, ULONG in_len,
	PVOID out, ULONG out_len, PULONG transferred);
NTSTATUS control_get_ea(struct mount *m, const char *path, PFILE_FULL_EA_INFORMATION ea,
	ULONG length, PULONG transferred);
NTSTATUS control_set_ea(struct mount *m, const char *path, PFILE_FULL_EA_INFORMATION ea,
	ULONG length);

#endif /* __ltfs_mount_h__ */
