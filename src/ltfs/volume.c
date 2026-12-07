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

/* Bringing the LTFS volume on the cartridge up before the drive appears, and down after. */

#include "ltfs/ltfs.h"
#include "engine/ltfs_fsops.h"
#include "engine/pathname.h"
#include "engine/periodic_sync.h"
#include "engine/iosched.h"
#include "engine/kmi.h"
#include "engine/tape.h"
#include "engine/ltfs_internal.h"

#include <shlobj.h>

/* After a failed mount, a medium whose MAM records a permanent write error may still be readable
 * from the newest index on either partition */
static int mount_after_write_error(struct ltfs_volume *vol)
{
	static const struct { unsigned char state; const char *info, *err; } lock_states[] = {
		{ PWE_MAM,       "14481I", "14482E" },
		{ DPPWE_MAM,     "14483I", "14484E" },
		{ IPPWE_MAM,     "14485I", "14486E" },
		{ DP_IP_PWE_MAM, "14487I", "14488E" },
	};
	size_t i;

	for (i = 0; i < ARRAYSIZE(lock_states); ++i) {
		if (vol->mam_attr.volumelockstate != lock_states[i].state)
			continue;
		ltfsmsg(LTFS_INFO, lock_states[i].info);
		if (ltfs_mount_latest_index_either_partition(vol)) {
			ltfsmsg(LTFS_ERR, lock_states[i].err);
			return -LTFS_INDEX_INVALID;
		}
		return 0;
	}
	return -1;
}

/* Decide whether the medium must be mounted read-only, saying why. */
static int check_readonly(struct mount *m)
{
	struct ltfs_volume *vol = m->vol;
	int ret = ltfs_get_tape_readonly(vol);

	if (ret < 0 && ret != -LTFS_WRITE_PROTECT && ret != -LTFS_WRITE_ERROR &&
		ret != -LTFS_NO_SPACE && ret != -LTFS_LESS_SPACE) {
		ltfsmsg(LTFS_ERR, "14018E");
		return ret;
	}

	if (ret == -LTFS_WRITE_PROTECT || ret == -LTFS_WRITE_ERROR || ret == -LTFS_NO_SPACE) {
		m->vol_readonly = true;
		ret = ltfs_get_partition_readonly(ltfs_ip_id(vol), vol);
		if (ret == -LTFS_WRITE_PROTECT || ret == -LTFS_WRITE_ERROR) {
			if (vol->rollback_mount)
				ltfsmsg(LTFS_INFO, "14072I", m->rollback_gen);
			else if (ltfs_get_tape_logically_readonly(vol) == -LTFS_LOGICAL_WRITE_PROTECT)
				ltfsmsg(LTFS_INFO, "14118I"); /* incompatible medium */
			else
				ltfsmsg(LTFS_INFO, "14019I"); /* really write protected */
		} else if (ret == -LTFS_NO_SPACE)
			ltfsmsg(LTFS_INFO, "14073I"); /* index partition past early warning */
		else
			ltfsmsg(LTFS_INFO, "14074I"); /* data partition past early warning */
	} else if (ret == -LTFS_LESS_SPACE) {
		m->vol_readonly = true;
		ltfsmsg(LTFS_INFO, "14071I");
	} else if (m->rollback_gen) {
		m->vol_readonly = true;
		ltfsmsg(LTFS_INFO, "14072I", m->rollback_gen);
	}
	return 0;
}

/* Where index backups go */
static void save_index(struct mount *m, char *reason)
{
	char *dir = nullptr;

	if (ltfs_asprintf(&dir, "%s\\Indexes", m->work_directory) < 0)
		return;
	if (mkdir_p(dir) == 0)
		ltfs_save_index_to_disk(dir, reason, false, m->vol);
	free(dir);
}

int volume_mount(struct mount *m)
{
	struct ltfs_volume *vol;
	char *rules;
	int ret;

	/* Start profilers before the device opens so mount-time tape commands are recorded */
	ltfs_trace_set_work_dir(m->work_directory);
	if (m->request_profiler) {
		ret = ltfs_profiler_set(PROF_REQ | PROF_IOSCHED | PROF_DRIVER);
		if (ret < 0)
			ltfsmsg(LTFS_WARN, "14494W", m->work_directory, ret);
	}

	if (ltfs_volume_alloc("ltfs", &m->vol) < 0) {
		ltfsmsg(LTFS_ERR, "14011E");
		return -LTFS_NO_MEMORY;
	}
	vol = m->vol;
	ltfs_use_atime(m->atime, vol);
	vol->livelink = m->livelink;

	ret = ltfs_device_open(m->devname, m->request_profiler ?
		tape_profiler_ops(m->driver_plugin.ops) : m->driver_plugin.ops, vol);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "10004E", m->devname);
		goto out_free;
	}
	ret = ltfs_parse_tape_backend_opts(&m->opts, vol);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "14012E");
		goto out_close;
	}

	if (m->kmi_backend) {
		ret = kmi_init(&m->kmi_plugin, vol);
		if (ret < 0) {
			ltfsmsg(LTFS_ERR, "14089E");
			goto out_close;
		}
		ret = ltfs_parse_kmi_backend_opts(&m->opts, vol);
		if (ret < 0) {
			ltfsmsg(LTFS_ERR, "14090E");
			goto out_close;
		}
		ret = tape_clear_key(vol->device, vol->kmi_handle);
		if (ret < 0)
			goto out_close;
	}

	/* Every option has now been offered to whatever takes it */
	if (ltfs_options_unused(&m->opts)) {
		ltfsmsg(LTFS_ERR, "9010E", ltfs_options_unused(&m->opts));
		ret = -LTFS_BAD_ARG;
		goto out_close;
	}

	/* Without a known end of data, appending could overwrite what is on the tape */
	if (m->skip_eod_check) {
		ltfsmsg(LTFS_INFO, "14076I");
		ltfsmsg(LTFS_INFO, "14077I");
		vol->skip_eod_check = true;
		m->readonly = true;
	}

	/* HPE LTO-7 and later drives support append-only mode */
	vol->append_only_mode = m->append_only_mode;
	ret = ltfs_setup_device(vol);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "14075E");
		if (ret != -EDEV_NO_MEDIUM && ret != -LTFS_NO_MEDIUM)
			ret = -LTFS_UNSUPPORTED_MEDIUM;
		goto out_close;
	}

	/* No index means an inconsistent tape, typically one with a huge index */
	if (! vol->index) {
		ret = -LTFS_INDEX_INVALID;
		goto out_close;
	}

	ret = ltfs_mount(false, false, false, false, m->rollback_gen, vol);
	if (ret < 0) {
		int recovered = mount_after_write_error(vol);
		if (recovered < 0 && ret == -LTFS_NO_MEMORY) {
			ltfsmsg(LTFS_ERR, "14489E");
			ltfs_index_free_force(&vol->index);
		} else if (recovered < 0)
			ltfsmsg(LTFS_ERR, "14013E", ret);
		if (recovered != 0)
			goto out_close;
	}

	/* Data placement rules given at mount time */
	if (m->index_rules) {
		ret = pathname_format(m->index_rules, &rules, false, false);
		if (ret < 0) {
			ltfsmsg(LTFS_ERR, "14016E", ret);
			goto out_unmount;
		}
		ret = ltfs_override_policy(rules, false, vol);
		free(rules);
		if (ret == -LTFS_POLICY_IMMUTABLE)
			ltfsmsg(LTFS_WARN, "14015W");
		else if (ret < 0) {
			ltfsmsg(LTFS_ERR, "14017E", ret);
			goto out_unmount;
		}
	}

	ltfs_set_scheduler_cache(m->min_pool_size, m->max_pool_size, vol);

	ret = check_readonly(m);
	if (ret < 0)
		goto out_unmount;
	ltfs_update_volumelockstate(vol);
	if (ltfs_set_archivemanager_media_readonly(vol) == 1) {
		ltfsmsg(LTFS_INFO, "17351I");
		m->vol_readonly = true;
	}
	if (m->readonly) {
		m->vol_readonly = true;
		ltfs_fsops_set_write_protected(vol);
	}

	vol->iosched_handle = nullptr;
	if (m->iosched_backend && iosched_init(&m->iosched_plugin, vol) < 0)
		ltfsmsg(LTFS_WARN, "14028W"); /* performance down, memory usage up */

	if (m->sync_type == LTFS_SYNC_TIME)
		periodic_sync_thread_init(m->sync_time, vol);
	if (m->capture_index)
		save_index(m, nullptr);
	return 0;

out_unmount:
	ltfs_unmount(SYNC_UNMOUNT, vol);
out_close:
	ltfs_device_close(vol);
out_free:
	ltfs_volume_free(&m->vol);
	return ret < 0 ? ret : -LTFS_UNSUPPORTED_MEDIUM;
}

void volume_unmount(struct mount *m)
{
	struct ltfs_volume *vol = m->vol;
	int ret;

	if (! vol)
		return;

	if (periodic_sync_thread_initialized(vol))
		periodic_sync_thread_destroy(vol);

	ltfs_fsops_flush(nullptr, true, vol);
	if (iosched_initialized(vol))
		iosched_destroy(vol);
	if (kmi_initialized(vol))
		kmi_destroy(vol);

	vol->append_only_mode = m->append_only_mode;
	ltfs_unmount(SYNC_UNMOUNT, vol);
	if (m->capture_index)
		save_index(m, SYNC_UNMOUNT);

	if (m->request_trace) {
		ret = ltfs_trace_dump(LTFS_TRACE_FILE);
		if (ret < 0)
			ltfsmsg(LTFS_WARN, "14493W", m->work_directory, LTFS_TRACE_FILE, ret);
		else
			ltfsmsg(LTFS_INFO, "14492I", m->work_directory, LTFS_TRACE_FILE);
	}

	if (m->eject)
		ltfs_eject_tape(vol);
	ltfs_device_close(vol);
	ltfs_volume_free(&m->vol);

	/* Stop profilers last so eject and device close are recorded */
	if (m->request_profiler)
		ltfs_profiler_set(0);
}

/*
 * Explorer: show the cartridge's full name (a volume label holds only 32 characters) and the
 * tape drive icon on the drive letter, through the DriveIcons override. Explorer honours the
 * override under HKCU first, then HKLM; which one counts depends on whether ltfs.exe runs
 * elevated, so both are written. Best effort: failures are ignored.
 */
static const HKEY drive_icon_roots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };

static void drive_icons_key(wchar_t letter, const wchar_t *sub, wchar_t *key, size_t size)
{
	swprintf(key, size, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\DriveIcons\\%c%s%s",
		letter, sub ? L"\\" : L"", sub ? sub : L"");
}

static void set_default_value(HKEY root, const wchar_t *key, const wchar_t *value)
{
	RegSetKeyValueW(root, key, nullptr, REG_SZ, value, (DWORD)((wcslen(value) + 1) * sizeof(wchar_t)));
}

void explorer_present(struct mount *m)
{
	wchar_t key[160], icon[MAX_PATH + 4], *label = nullptr;
	char *name = nullptr;
	size_t i;

	if (! m->drive_letter)
		return;
	if (ltfs_get_volume_name(&name, m->vol) >= 0 && name && name[0])
		label = utf8_to_wide(name);
	free(name);

	/* The drive icon is the first icon in ltfs.exe */
	if (GetModuleFileNameW(nullptr, icon, MAX_PATH) >= MAX_PATH)
		icon[0] = L'\0';
	wcscat_s(icon, ARRAYSIZE(icon), L",0");

	for (i = 0; i < ARRAYSIZE(drive_icon_roots); ++i) {
		drive_icons_key(m->drive_letter, L"DefaultIcon", key, ARRAYSIZE(key));
		set_default_value(drive_icon_roots[i], key, icon);
		drive_icons_key(m->drive_letter, L"DefaultLabel", key, ARRAYSIZE(key));
		if (label)
			set_default_value(drive_icon_roots[i], key, label);
		else
			RegDeleteKeyW(drive_icon_roots[i], key);
	}
	free(label);
	SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

void explorer_forget(struct mount *m)
{
	wchar_t key[160];
	size_t i;

	if (! m->drive_letter)
		return;
	drive_icons_key(m->drive_letter, nullptr, key, ARRAYSIZE(key));
	for (i = 0; i < ARRAYSIZE(drive_icon_roots); ++i)
		RegDeleteTreeW(drive_icon_roots[i], key);
	SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}
