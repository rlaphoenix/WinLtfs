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

/*
 * The file system WinFsp presents to Windows: each callback maps a Windows file system request
 * onto the LTFS engine. Paths reach the engine as UTF-8 with '/' separators.
 */

#include "ltfs/ltfs.h"
#include "engine/ltfs_fsops.h"
#include "engine/errormap.h"
#include "engine/xattr.h"
#include "engine/fs.h"

#include <sddl.h>

/* FILETIME counts 100ns intervals since 1601-01-01 UTC; this is its value at 1970-01-01 */
#define FILETIME_UNIX_EPOCH 116444736000000000LL

/* An open file or directory */
struct file {
	struct dentry *d;
	bool open_write;     /**< Opened with write access */
	bool dirty;          /**< Written through this handle */
	PVOID dir_buffer;    /**< Directory listing, kept between ReadDirectory calls */
};

static struct mount *mount_of(FSP_FILE_SYSTEM *fs)
{
	return fs->UserContext;
}

/* "\dir\file" -> "/dir/file" */
static char *to_path(PCWSTR name)
{
	char *path = wide_to_utf8(name), *c;

	if (path)
		for (c = path; *c; ++c)
			if (*c == '\\')
				*c = '/';
	return path;
}

static UINT64 to_filetime(const struct ltfs_timespec *t)
{
	int64_t v = t->tv_sec * 10000000LL + t->tv_nsec / 100 + FILETIME_UNIX_EPOCH;

	return v < 0 ? 0 : (UINT64)v; /* before 1601: the earliest time Windows can show */
}

static struct ltfs_timespec from_filetime(UINT64 ft)
{
	int64_t v = (int64_t)ft - FILETIME_UNIX_EPOCH;
	struct ltfs_timespec t = { v / 10000000, (long)(v % 10000000) * 100 };

	if (t.tv_nsec < 0) {
		t.tv_nsec += 1000000000;
		--t.tv_sec;
	}
	return t;
}

/* Collapse "." and ".." in a '/'-separated path, in place. Returns false if it leaves the root. */
static bool normalize_path(char *path)
{
	char *out = path, *seg = path, *end;
	size_t len;

	while (*seg) {
		while (*seg == '/')
			++seg;
		end = seg + strcspn(seg, "/");
		len = (size_t)(end - seg);
		if (len == 1 && seg[0] == '.') {
			/* skip */
		} else if (len == 2 && seg[0] == '.' && seg[1] == '.') {
			if (out == path)
				return false;
			while (out > path && *--out != '/')
				;
		} else if (len) {
			*out++ = '/';
			memmove(out, seg, len);
			out += len;
		}
		seg = end;
	}
	if (out == path)
		*out++ = '/';
	*out = '\0';
	return true;
}

/* Whether the symbolic link at path points at a directory. Windows marks directory links. */
static bool link_is_directory(struct mount *m, const char *path)
{
	char target[4096], *resolved = nullptr, *slash;
	struct dentry_attr attr;
	ltfs_file_id id;
	bool isdir = false;

	if (ltfs_fsops_readlink_path(path, target, sizeof(target), &id, m->vol) < 0)
		return false;
	if (target[0] == '/')
		resolved = _strdup(target);
	else if ((slash = strrchr(path, '/')))
		ltfs_asprintf(&resolved, "%.*s/%s", (int)(slash - path), path, target);
	if (resolved && normalize_path(resolved) &&
		ltfs_fsops_getattr_path(resolved, &attr, &id, m->vol) == 0 && ! attr.isslink)
		isdir = attr.isdir;
	free(resolved);
	return isdir;
}

static UINT32 file_attributes(const struct dentry_attr *a, bool link_to_dir)
{
	UINT32 attributes = a->isdir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;

	if (a->isslink)
		attributes = FILE_ATTRIBUTE_REPARSE_POINT | (link_to_dir ? FILE_ATTRIBUTE_DIRECTORY : 0);
	else if (a->readonly)
		attributes |= FILE_ATTRIBUTE_READONLY;
	return attributes;
}

static void fill_info(const struct dentry_attr *a, bool link_to_dir, FSP_FSCTL_FILE_INFO *fi)
{
	uint64_t unit = a->blocksize ? a->blocksize : 1, used;

	memset(fi, 0, sizeof(*fi));
	fi->FileAttributes = file_attributes(a, link_to_dir);
	if (a->isslink)
		fi->ReparseTag = IO_REPARSE_TAG_SYMLINK;
	if (! a->isdir && ! a->isslink) {
		fi->FileSize = a->size;
		/* Tape space is used a block at a time; it never reads below the file size */
		used = a->alloc_size > a->size ? a->alloc_size : a->size;
		fi->AllocationSize = (used + unit - 1) / unit * unit;
	}
	fi->CreationTime = to_filetime(&a->create_time);
	fi->LastAccessTime = to_filetime(&a->access_time);
	fi->LastWriteTime = to_filetime(&a->modify_time);
	fi->ChangeTime = to_filetime(&a->change_time);
	fi->IndexNumber = a->uid;
}

/* The path of an open file now: another handle may have renamed it or a directory above it */
static char *path_of(struct mount *m, struct file *f)
{
	char *path = nullptr;

	if (f->d && ! f->d->deleted && ltfs_get_volume_lock(false, m->vol) == 0) {
		fs_dentry_lookup(f->d, &path);
		releaseread_mrsw(&m->vol->lock);
	}
	return path;
}

static NTSTATUS file_info(struct mount *m, struct file *f, FSP_FSCTL_FILE_INFO *fi)
{
	struct dentry_attr attr;
	bool link_to_dir = false;
	char *path;
	int ret;

	if (! f->d)
		return STATUS_FILE_DELETED; /* lost while being turned into a link */
	ret = ltfs_fsops_getattr(f->d, &attr, m->vol);
	if (ret < 0)
		return errormap_ntstatus(ret);
	if (attr.isslink && (path = path_of(m, f))) {
		link_to_dir = link_is_directory(m, path);
		free(path);
	}
	fill_info(&attr, link_to_dir, fi);
	return STATUS_SUCCESS;
}

/*
 * Symbolic links. LTFS stores POSIX link targets: relative ones, or absolute ones that start at
 * the volume root. Windows gets a relative link either way, so the link resolves whatever drive
 * letter or directory the volume is mounted on.
 */
static NTSTATUS symlink_reparse_data(const char *path, const char *target, PVOID buf, PSIZE_T psize)
{
	REPARSE_DATA_BUFFER *r = buf;
	char *rel = nullptr, *c;
	wchar_t *wide;
	size_t depth = 0, len, need;
	const char *p;
	NTSTATUS status = STATUS_SUCCESS;

	if (target[0] == '/') {
		/* "/a/b" seen from "/x/y/link" is "../../a/b" */
		for (p = path + 1; *p; ++p)
			if (*p == '/')
				++depth;
		need = depth * 3 + strlen(target) + 1;
		rel = malloc(need);
		if (! rel)
			return STATUS_INSUFFICIENT_RESOURCES;
		rel[0] = '\0';
		while (depth--)
			strcat_s(rel, need, "../");
		strcat_s(rel, need, target + 1);
	} else
		rel = _strdup(target);
	if (! rel)
		return STATUS_INSUFFICIENT_RESOURCES;
	for (c = rel; *c; ++c)
		if (*c == '/')
			*c = '\\';

	wide = utf8_to_wide(rel);
	free(rel);
	if (! wide)
		return STATUS_OBJECT_NAME_INVALID;
	len = wcslen(wide) * sizeof(wchar_t);
	need = FIELD_OFFSET(REPARSE_DATA_BUFFER, SymbolicLinkReparseBuffer.PathBuffer) + 2 * len;
	if (need > USHRT_MAX + REPARSE_DATA_BUFFER_HEADER_SIZE)
		status = STATUS_NAME_TOO_LONG;
	else if (*psize < need)
		status = STATUS_BUFFER_TOO_SMALL;
	else {
		r->ReparseTag = IO_REPARSE_TAG_SYMLINK;
		r->ReparseDataLength = (USHORT)(need - REPARSE_DATA_BUFFER_HEADER_SIZE);
		r->Reserved = 0;
		r->SymbolicLinkReparseBuffer.SubstituteNameOffset = 0;
		r->SymbolicLinkReparseBuffer.SubstituteNameLength = (USHORT)len;
		r->SymbolicLinkReparseBuffer.PrintNameOffset = (USHORT)len;
		r->SymbolicLinkReparseBuffer.PrintNameLength = (USHORT)len;
		r->SymbolicLinkReparseBuffer.Flags = SYMLINK_FLAG_RELATIVE;
		memcpy(r->SymbolicLinkReparseBuffer.PathBuffer, wide, len);
		memcpy((char *)r->SymbolicLinkReparseBuffer.PathBuffer + len, wide, len);
		*psize = need;
	}
	free(wide);
	return status;
}

/* The LTFS target for a Windows symbolic link, or NULL if it cannot be stored */
static char *symlink_target(struct mount *m, const REPARSE_DATA_BUFFER *r, SIZE_T size)
{
	const WCHAR *name;
	USHORT len;
	wchar_t *wide;
	char *target, *c;

	if (size < FIELD_OFFSET(REPARSE_DATA_BUFFER, SymbolicLinkReparseBuffer.PathBuffer) ||
		r->ReparseTag != IO_REPARSE_TAG_SYMLINK)
		return nullptr;
	name = (const WCHAR *)((const char *)r->SymbolicLinkReparseBuffer.PathBuffer +
		r->SymbolicLinkReparseBuffer.SubstituteNameOffset);
	len = r->SymbolicLinkReparseBuffer.SubstituteNameLength / sizeof(WCHAR);
	if ((const char *)(name + len) > (const char *)r + size)
		return nullptr;

	/* An absolute link into this drive becomes volume-relative ("\??\T:\a" -> "\a") */
	if (! (r->SymbolicLinkReparseBuffer.Flags & SYMLINK_FLAG_RELATIVE) && len >= 6 &&
		! wcsncmp(name, L"\\??\\", 4) && name[5] == L':' && m->drive_letter &&
		towupper(name[4]) == m->drive_letter) {
		name += 6;
		len -= 6;
	}

	wide = malloc(((size_t)len + 1) * sizeof(wchar_t));
	if (! wide)
		return nullptr;
	memcpy(wide, name, len * sizeof(wchar_t));
	wide[len] = L'\0';
	target = wide_to_utf8(wide);
	free(wide);
	if (target)
		for (c = target; *c; ++c)
			if (*c == '\\')
				*c = '/';
	return target;
}

static NTSTATUS get_reparse_by_name([[maybe_unused]] FSP_FILE_SYSTEM *fs, PVOID context, PWSTR name,
	[[maybe_unused]] BOOLEAN is_directory, PVOID buf, PSIZE_T psize)
{
	struct mount *m = context;
	char *path = to_path(name), target[4096];
	ltfs_file_id id;
	NTSTATUS status;

	if (! path)
		return STATUS_OBJECT_NAME_INVALID;
	if (ltfs_fsops_readlink_path(path, target, sizeof(target), &id, m->vol) < 0)
		status = STATUS_NOT_A_REPARSE_POINT;
	else if (buf)
		status = symlink_reparse_data(path, target, buf, psize);
	else
		status = STATUS_SUCCESS;
	free(path);
	return status;
}

/*
 * Volume
 */

static NTSTATUS GetVolumeInfo(FSP_FILE_SYSTEM *fs, FSP_FSCTL_VOLUME_INFO *info)
{
	struct mount *m = mount_of(fs);
	struct device_capacity cap = { 0 };
	char *name = nullptr;
	wchar_t *wname;
	uint64_t bs = m->vol->label->blocksize;
	size_t len;

	if (ltfs_capacity_data(&cap, m->vol) == 0) {
		info->TotalSize = (UINT64)cap.total_dp * bs;
		info->FreeSize = (UINT64)cap.remaining_dp * bs;
	}

	/* The cartridge's own name, as far as a Windows volume label can hold it */
	info->VolumeLabelLength = 0;
	if (ltfs_get_volume_name(&name, m->vol) >= 0 && name && (wname = utf8_to_wide(name))) {
		len = wcslen(wname);
		if (len > ARRAYSIZE(info->VolumeLabel))
			len = ARRAYSIZE(info->VolumeLabel);
		memcpy(info->VolumeLabel, wname, len * sizeof(wchar_t));
		info->VolumeLabelLength = (UINT16)(len * sizeof(wchar_t));
		free(wname);
	}
	free(name);
	return STATUS_SUCCESS;
}

/*
 * Names, security and attributes
 */

static NTSTATUS GetSecurityByName(FSP_FILE_SYSTEM *fs, PWSTR name, PUINT32 pattributes,
	PSECURITY_DESCRIPTOR sd, SIZE_T *psd_size)
{
	struct mount *m = mount_of(fs);
	struct dentry_attr attr;
	ltfs_file_id id;
	char *path;
	int ret;

	if (FspFileSystemFindReparsePoint(fs, get_reparse_by_name, m, name, pattributes))
		return STATUS_REPARSE;

	path = to_path(name);
	if (! path)
		return STATUS_OBJECT_NAME_INVALID;
	ret = ltfs_fsops_getattr_path(path, &attr, &id, m->vol);
	if (ret == 0 && pattributes)
		*pattributes = file_attributes(&attr, attr.isslink && link_is_directory(m, path));
	free(path);
	if (ret < 0)
		return errormap_ntstatus(ret);

	if (psd_size) {
		if (*psd_size < m->security_size) {
			*psd_size = m->security_size;
			return STATUS_BUFFER_OVERFLOW;
		}
		*psd_size = m->security_size;
		if (sd)
			memcpy(sd, m->security, m->security_size);
	}
	return STATUS_SUCCESS;
}

static NTSTATUS GetSecurity(FSP_FILE_SYSTEM *fs, [[maybe_unused]] PVOID context, PSECURITY_DESCRIPTOR sd,
	SIZE_T *psd_size)
{
	struct mount *m = mount_of(fs);

	if (*psd_size < m->security_size) {
		*psd_size = m->security_size;
		return STATUS_BUFFER_OVERFLOW;
	}
	*psd_size = m->security_size;
	if (sd)
		memcpy(sd, m->security, m->security_size);
	return STATUS_SUCCESS;
}

/* LTFS keeps no permissions: accept and drop them, so copies that carry an ACL still succeed */
static NTSTATUS SetSecurity([[maybe_unused]] FSP_FILE_SYSTEM *fs, [[maybe_unused]] PVOID context, [[maybe_unused]] SECURITY_INFORMATION what,
	[[maybe_unused]] PSECURITY_DESCRIPTOR sd)
{
	return STATUS_SUCCESS;
}

/*
 * Opening and closing
 */

static NTSTATUS open_file(struct mount *m, const char *path, bool write, PVOID *pcontext,
	FSP_FSCTL_FILE_INFO *fi)
{
	struct file *f = calloc(1, sizeof(*f));
	NTSTATUS status;
	int ret;

	if (! f)
		return STATUS_INSUFFICIENT_RESOURCES;
	f->open_write = write;
	ret = ltfs_fsops_open(path, write, true, &f->d, m->vol);
	if (ret < 0) {
		free(f);
		return errormap_ntstatus(ret);
	}
	status = file_info(m, f, fi);
	if (! NT_SUCCESS(status)) {
		ltfs_fsops_close(f->d, false, write, true, m->vol);
		free(f);
		return status;
	}
	*pcontext = f;
	return STATUS_SUCCESS;
}

static NTSTATUS Open(FSP_FILE_SYSTEM *fs, PWSTR name, [[maybe_unused]] UINT32 options, UINT32 access,
	PVOID *pcontext, FSP_FSCTL_FILE_INFO *fi)
{
	char *path = to_path(name);
	NTSTATUS status;

	if (! path)
		return STATUS_OBJECT_NAME_INVALID;
	status = open_file(mount_of(fs), path, access & (FILE_WRITE_DATA | FILE_APPEND_DATA), pcontext, fi);
	free(path);
	return status;
}

static NTSTATUS create_symlink(struct mount *m, const char *path, const char *target)
{
	ltfs_file_id id;

	return errormap_ntstatus(ltfs_fsops_symlink_path(target, path, &id, m->vol));
}

static NTSTATUS CreateEx(FSP_FILE_SYSTEM *fs, PWSTR name, UINT32 options, [[maybe_unused]] UINT32 access,
	UINT32 attributes, [[maybe_unused]] PSECURITY_DESCRIPTOR sd, [[maybe_unused]] UINT64 allocation, PVOID extra, ULONG extra_len,
	BOOLEAN extra_is_reparse, PVOID *pcontext, FSP_FSCTL_FILE_INFO *fi)
{
	struct mount *m = mount_of(fs);
	bool isdir = options & FILE_DIRECTORY_FILE;
	struct dentry *d;
	char *path, *target;
	NTSTATUS status;
	int ret;

	path = to_path(name);
	if (! path)
		return STATUS_OBJECT_NAME_INVALID;

	/* Keep Explorer from putting a recycle bin on the tape */
	if (isdir && ! _stricmp(path, "/$RECYCLE.BIN")) {
		free(path);
		return STATUS_ACCESS_DENIED;
	}

	if (extra && extra_len && extra_is_reparse) {
		target = symlink_target(m, extra, extra_len);
		status = target ? create_symlink(m, path, target) : STATUS_IO_REPARSE_TAG_MISMATCH;
		free(target);
	} else {
		ret = ltfs_fsops_create(path, isdir, attributes & FILE_ATTRIBUTE_READONLY, &d, m->vol);
		status = errormap_ntstatus(ret);
		if (ret == 0)
			ltfs_fsops_close(d, false, true, true, m->vol);
	}
	if (NT_SUCCESS(status))
		status = open_file(m, path, ! isdir, pcontext, fi);
	if (NT_SUCCESS(status) && extra && extra_len && ! extra_is_reparse)
		status = control_set_ea(m, path, extra, extra_len);
	free(path);
	return status;
}

static NTSTATUS Overwrite(FSP_FILE_SYSTEM *fs, PVOID context, UINT32 attributes, BOOLEAN replace,
	[[maybe_unused]] UINT64 allocation, FSP_FSCTL_FILE_INFO *fi)
{
	struct mount *m = mount_of(fs);
	struct file *f = context;
	int ret;

	ret = ltfs_fsops_truncate(f->d, 0, m->vol);
	if (ret == 0 && (replace || (attributes & FILE_ATTRIBUTE_READONLY)))
		ret = ltfs_fsops_set_readonly(f->d, attributes & FILE_ATTRIBUTE_READONLY, m->vol);
	if (ret < 0)
		return errormap_ntstatus(ret);
	f->dirty = true;
	return file_info(m, f, fi);
}

static VOID Cleanup(FSP_FILE_SYSTEM *fs, PVOID context, [[maybe_unused]] PWSTR name, ULONG flags)
{
	struct mount *m = mount_of(fs);
	ltfs_file_id id;
	char *path;

	/* upper case on this case-insensitive volume */
	if ((flags & FspCleanupDelete) && (path = path_of(m, context))) {
		ltfs_fsops_unlink(path, &id, m->vol);
		free(path);
	}
}

static VOID Close(FSP_FILE_SYSTEM *fs, PVOID context)
{
	struct mount *m = mount_of(fs);
	struct file *f = context;
	bool written = f->d && f->open_write && ! f->d->isdir;
	char *path = f->dirty ? path_of(m, f) : nullptr; /* for a message; the close may free the dentry */
	int ret = 0;

	/* Once its data is on the medium the file is no longer open for write in the index. The
	 * dentry may be freed by the close below, so this comes first. */
	if (written) {
		if (f->dirty)
			ret = ltfs_fsops_flush(f->d, false, m->vol);
		if (ret == 0) {
			acquirewrite_mrsw(&f->d->meta_lock);
			f->d->openforwrite = false;
			releasewrite_mrsw(&f->d->meta_lock);
		}
	}
	if (! f->d)
		;
	else if (ltfs_fsops_close(f->d, f->dirty, f->open_write, true, m->vol) < 0 || ret < 0)
		ltfsmsg(LTFS_ERR, "14022E", path ? path : "?");
	else if (f->dirty && m->sync_type == LTFS_SYNC_CLOSE)
		ltfs_sync_index(SYNC_CLOSE, true, m->vol);

	FspFileSystemDeleteDirectoryBuffer(&f->dir_buffer);
	free(path);
	free(f);
}

/*
 * Data
 */

static NTSTATUS Read(FSP_FILE_SYSTEM *fs, PVOID context, PVOID buf, UINT64 offset, ULONG length,
	PULONG transferred)
{
	struct mount *m = mount_of(fs);
	struct file *f = context;
	ptrdiff_t n;

	n = ltfs_fsops_read(f->d, buf, length, (int64_t)offset, m->vol);
	if (n < 0)
		return errormap_ntstatus((int)n);
	*transferred = (ULONG)n;
	return (n == 0 && length) ? STATUS_END_OF_FILE : STATUS_SUCCESS;
}

static NTSTATUS Write(FSP_FILE_SYSTEM *fs, PVOID context, PVOID buf, UINT64 offset, ULONG length,
	BOOLEAN to_end, BOOLEAN constrained, PULONG transferred, FSP_FSCTL_FILE_INFO *fi)
{
	struct mount *m = mount_of(fs);
	struct file *f = context;
	struct dentry_attr attr;
	int ret;

	if (to_end || constrained) {
		ret = ltfs_fsops_getattr(f->d, &attr, m->vol);
		if (ret < 0)
			return errormap_ntstatus(ret);
		if (to_end)
			offset = attr.size;
		/* Constrained (paging) writes never extend the file */
		if (constrained) {
			if (offset >= attr.size) {
				*transferred = 0;
				return file_info(m, f, fi);
			}
			if (offset + length > attr.size)
				length = (ULONG)(attr.size - offset);
		}
	}

	/* A full medium fails the write: reporting success would let a move delete its source */
	ret = ltfs_fsops_write(f->d, buf, length, (int64_t)offset, true, m->vol);
	if (ret < 0)
		return errormap_ntstatus(ret);
	f->dirty = true;
	*transferred = length;
	return file_info(m, f, fi);
}

static NTSTATUS Flush(FSP_FILE_SYSTEM *fs, PVOID context, FSP_FSCTL_FILE_INFO *fi)
{
	struct mount *m = mount_of(fs);
	struct file *f = context;
	int ret;

	/* Flushing the volume writes everything buffered, then an index, so the tape is consistent */
	if (! f) {
		ret = ltfs_fsops_flush(nullptr, false, m->vol);
		if (ret == 0)
			ret = ltfs_sync_index(SYNC_EXPLICIT, true, m->vol);
		return errormap_ntstatus(ret);
	}

	if (f->dirty) {
		ret = ltfs_fsops_flush(f->d, false, m->vol);
		if (ret < 0) {
			char *path = path_of(m, f);
			ltfsmsg(LTFS_ERR, "14022E", path ? path : "?");
			free(path);
			return errormap_ntstatus(ret);
		}
	}
	return file_info(m, f, fi);
}

static NTSTATUS GetFileInfo(FSP_FILE_SYSTEM *fs, PVOID context, FSP_FSCTL_FILE_INFO *fi)
{
	return file_info(mount_of(fs), context, fi);
}

static NTSTATUS SetBasicInfo(FSP_FILE_SYSTEM *fs, PVOID context, UINT32 attributes,
	UINT64 created, UINT64 accessed, UINT64 written, UINT64 changed, FSP_FSCTL_FILE_INFO *fi)
{
	struct mount *m = mount_of(fs);
	struct file *f = context;
	struct dentry_attr attr;
	struct ltfs_timespec ts[4];
	int ret;

	ret = ltfs_fsops_getattr(f->d, &attr, m->vol);
	if (ret == 0 && attributes != INVALID_FILE_ATTRIBUTES && ! attr.isslink &&
		(bool)(attributes & FILE_ATTRIBUTE_READONLY) != attr.readonly)
		ret = ltfs_fsops_set_readonly(f->d, attributes & FILE_ATTRIBUTE_READONLY, m->vol);

	if (ret == 0 && (created || accessed || written || changed)) {
		ts[0] = accessed ? from_filetime(accessed) : attr.access_time;
		ts[1] = written ? from_filetime(written) : attr.modify_time;
		ts[2] = created ? from_filetime(created) : attr.create_time;
		ts[3] = changed ? from_filetime(changed) : attr.change_time;
		ret = ltfs_fsops_utimens_all(f->d, ts, m->vol);
	}
	if (ret < 0)
		return errormap_ntstatus(ret);
	return file_info(m, f, fi);
}

static NTSTATUS SetFileSize(FSP_FILE_SYSTEM *fs, PVOID context, UINT64 size, BOOLEAN allocation,
	FSP_FSCTL_FILE_INFO *fi)
{
	struct mount *m = mount_of(fs);
	struct file *f = context;
	struct dentry_attr attr;
	int ret;

	ret = ltfs_fsops_getattr(f->d, &attr, m->vol);
	if (ret < 0)
		return errormap_ntstatus(ret);
	/* Space on tape is not reserved ahead; only an allocation below the end of file cuts it */
	if (! allocation || size < attr.size) {
		ret = ltfs_fsops_truncate(f->d, (int64_t)size, m->vol);
		if (ret < 0)
			return errormap_ntstatus(ret);
		f->dirty = true;
	}
	return file_info(m, f, fi);
}

/*
 * Directories
 */

static int dir_has_entry(void *priv, [[maybe_unused]] const char *name, [[maybe_unused]] const struct dentry_attr *attr)
{
	*(bool *)priv = true;
	return 1;
}

static NTSTATUS CanDelete(FSP_FILE_SYSTEM *fs, PVOID context, [[maybe_unused]] PWSTR name)
{
	struct mount *m = mount_of(fs);
	struct file *f = context;
	bool has_entry = false;
	int ret;

	if (f->d == m->vol->index->root)
		return STATUS_CANNOT_DELETE;
	if (! f->d->isdir)
		return STATUS_SUCCESS;
	ret = ltfs_fsops_readdir_attr(f->d, dir_has_entry, &has_entry, m->vol);
	if (ret < 0)
		return errormap_ntstatus(ret);
	return has_entry ? STATUS_DIRECTORY_NOT_EMPTY : STATUS_SUCCESS;
}

static NTSTATUS Rename(FSP_FILE_SYSTEM *fs, PVOID context, [[maybe_unused]] PWSTR name, PWSTR new_name,
	BOOLEAN replace)
{
	struct mount *m = mount_of(fs);
	struct file *f = context;
	struct dentry_attr attr;
	ltfs_file_id id;
	char *from = path_of(m, f), *to = to_path(new_name);
	NTSTATUS status = STATUS_SUCCESS;
	int ret;

	if (! from || ! to) {
		free(from);
		free(to);
		return STATUS_OBJECT_NAME_INVALID;
	}

	/* LTFS replaces an existing target like POSIX rename does; Windows only does when asked, and
	 * never replaces a directory. A target that is the same file is a change of case. */
	if (ltfs_fsops_getattr_path(to, &attr, &id, m->vol) == 0 && attr.uid != f->d->uid) {
		if (! replace)
			status = STATUS_OBJECT_NAME_COLLISION;
		else if (attr.isdir)
			status = STATUS_ACCESS_DENIED;
	}
	if (NT_SUCCESS(status)) {
		ret = ltfs_fsops_rename(from, to, &id, m->vol);
		status = errormap_ntstatus(ret);
	}
	free(from);
	free(to);
	return status;
}

struct dir_fill {
	struct mount *m;
	struct file *dir;
	const char *path;    /**< of the directory */
	NTSTATUS status;
};

static bool add_dir_entry(struct dir_fill *fill, const char *name, const struct dentry_attr *attr,
	bool link_to_dir)
{
	union {
		FSP_FSCTL_DIR_INFO info;
		UINT8 buf[sizeof(FSP_FSCTL_DIR_INFO) + (LTFS_FILENAME_MAX * 3 + 1) * sizeof(WCHAR)];
	} u;
	int len;

	len = MultiByteToWideChar(CP_UTF8, 0, name, -1, u.info.FileNameBuf,
		(sizeof(u.buf) - sizeof(FSP_FSCTL_DIR_INFO)) / sizeof(WCHAR));
	if (len <= 0)
		return true; /* a name Windows cannot show is left out rather than ending the listing */
	memset(&u.info, 0, sizeof(FSP_FSCTL_DIR_INFO));
	u.info.Size = (UINT16)(sizeof(FSP_FSCTL_DIR_INFO) + (len - 1) * sizeof(WCHAR));
	fill_info(attr, link_to_dir, &u.info.FileInfo);
	return FspFileSystemFillDirectoryBuffer(&fill->dir->dir_buffer, &u.info, &fill->status);
}

static int fill_dir_entry(void *priv, const char *name, const struct dentry_attr *attr)
{
	struct dir_fill *fill = priv;
	char *path = nullptr;
	bool link_to_dir = false;

	if (attr->isslink && ltfs_asprintf(&path, "%s/%s", strcmp(fill->path, "/") ?
		fill->path : "", name) >= 0) {
		link_to_dir = link_is_directory(fill->m, path);
		free(path);
	}
	return add_dir_entry(fill, name, attr, link_to_dir) ? 0 : 1;
}

static NTSTATUS ReadDirectory(FSP_FILE_SYSTEM *fs, PVOID context, [[maybe_unused]] PWSTR pattern, PWSTR marker,
	PVOID buf, ULONG length, PULONG transferred)
{
	struct mount *m = mount_of(fs);
	struct file *f = context;
	struct dir_fill fill = { m, f, nullptr, STATUS_SUCCESS };
	struct dentry_attr attr;
	char *path = nullptr, *parent, *slash;
	ltfs_file_id id;
	int ret;

	if (FspFileSystemAcquireDirectoryBuffer(&f->dir_buffer, marker == nullptr, &fill.status)) {
		fill.path = path = path_of(m, f);
		if (! path)
			fill.status = STATUS_FILE_DELETED;
		/* "." and ".." for every directory but the root */
		else if (strcmp(path, "/") && ltfs_fsops_getattr(f->d, &attr, m->vol) == 0 &&
			add_dir_entry(&fill, ".", &attr, false)) {
			parent = _strdup(path);
			if (parent && (slash = strrchr(parent, '/'))) {
				slash[slash == parent] = '\0';
				if (ltfs_fsops_getattr_path(parent, &attr, &id, m->vol) == 0)
					add_dir_entry(&fill, "..", &attr, false);
			}
			free(parent);
		}
		if (NT_SUCCESS(fill.status)) {
			ret = ltfs_fsops_readdir_attr(f->d, fill_dir_entry, &fill, m->vol);
			if (ret < 0)
				fill.status = errormap_ntstatus(ret);
		}
		FspFileSystemReleaseDirectoryBuffer(&f->dir_buffer);
	}
	free(path);
	if (! NT_SUCCESS(fill.status))
		return fill.status;

	FspFileSystemReadDirectoryBuffer(&f->dir_buffer, marker, buf, length, transferred);
	return STATUS_SUCCESS;
}

/*
 * Reparse points (symbolic links)
 */

static NTSTATUS ResolveReparsePoints(FSP_FILE_SYSTEM *fs, PWSTR name, UINT32 index,
	BOOLEAN resolve_last, PIO_STATUS_BLOCK iosb, PVOID buf, PSIZE_T psize)
{
	return FspFileSystemResolveReparsePoints(fs, get_reparse_by_name, mount_of(fs), name, index,
		resolve_last, iosb, buf, psize);
}

static NTSTATUS GetReparsePoint(FSP_FILE_SYSTEM *fs, PVOID context, [[maybe_unused]] PWSTR name, PVOID buf,
	PSIZE_T psize)
{
	struct mount *m = mount_of(fs);
	struct file *f = context;
	char target[4096], *path;
	ltfs_file_id id;
	NTSTATUS status = STATUS_NOT_A_REPARSE_POINT;

	if (! f->d->isslink || ! (path = path_of(m, f)))
		return STATUS_NOT_A_REPARSE_POINT;
	if (ltfs_fsops_readlink_path(path, target, sizeof(target), &id, m->vol) == 0)
		status = symlink_reparse_data(path, target, buf, psize);
	free(path);
	return status;
}

/* Turning an existing (empty) file into a link: Windows creates links this way */
static NTSTATUS SetReparsePoint(FSP_FILE_SYSTEM *fs, PVOID context, [[maybe_unused]] PWSTR name, PVOID buf,
	SIZE_T size)
{
	struct mount *m = mount_of(fs);
	struct file *f = context;
	struct dentry_attr attr;
	ltfs_file_id id;
	char *target, *path;
	NTSTATUS status;
	int ret;

	path = path_of(m, f);
	target = symlink_target(m, buf, size);
	if (! path || ! target) {
		/* A pointer is indeterminate once freed: decide before freeing */
		status = path ? STATUS_IO_REPARSE_TAG_MISMATCH : STATUS_FILE_DELETED;
		free(path);
		free(target);
		return status;
	}
	ret = ltfs_fsops_getattr(f->d, &attr, m->vol);
	if (ret == 0 && (attr.isslink || attr.size)) {
		free(path);
		free(target);
		return attr.isslink ? STATUS_SUCCESS : STATUS_DIRECTORY_NOT_EMPTY;
	}

	/* Replace the node, then point this handle at the link */
	ltfs_fsops_close(f->d, false, f->open_write, true, m->vol);
	f->d = nullptr;
	ret = ltfs_fsops_unlink(path, &id, m->vol);
	status = ret < 0 ? errormap_ntstatus(ret) : create_symlink(m, path, target);
	free(target);
	ret = ltfs_fsops_open(path, false, true, &f->d, m->vol);
	free(path);
	f->open_write = false;
	f->dirty = false;
	if (ret < 0)
		return errormap_ntstatus(ret);
	return status;
}

static NTSTATUS DeleteReparsePoint([[maybe_unused]] FSP_FILE_SYSTEM *fs, [[maybe_unused]] PVOID context, [[maybe_unused]] PWSTR name, [[maybe_unused]] PVOID buf,
	[[maybe_unused]] SIZE_T size)
{
	return STATUS_INVALID_DEVICE_REQUEST;
}

/*
 * LTFS attributes: DeviceIoControl and extended attributes
 */

static NTSTATUS Control(FSP_FILE_SYSTEM *fs, PVOID context, UINT32 code, PVOID in, ULONG in_len,
	PVOID out, ULONG out_len, PULONG transferred)
{
	struct mount *m = mount_of(fs);
	char *path = path_of(m, context);
	NTSTATUS status = STATUS_FILE_DELETED;

	if (path)
		status = control_ioctl(m, path, code, in, in_len, out, out_len, transferred);
	free(path);
	return status;
}

static NTSTATUS GetEa(FSP_FILE_SYSTEM *fs, PVOID context, PFILE_FULL_EA_INFORMATION ea,
	ULONG length, PULONG transferred)
{
	struct mount *m = mount_of(fs);
	char *path = path_of(m, context);
	NTSTATUS status = STATUS_FILE_DELETED;

	if (path)
		status = control_get_ea(m, path, ea, length, transferred);
	free(path);
	return status;
}

static NTSTATUS SetEa(FSP_FILE_SYSTEM *fs, PVOID context, PFILE_FULL_EA_INFORMATION ea,
	ULONG length, FSP_FSCTL_FILE_INFO *fi)
{
	struct mount *m = mount_of(fs);
	char *path = path_of(m, context);
	NTSTATUS status = STATUS_FILE_DELETED;

	if (path)
		status = control_set_ea(m, path, ea, length);
	free(path);
	return NT_SUCCESS(status) ? file_info(m, context, fi) : status;
}

/* WinFsp stopped serving the volume on its own, for example because it is being uninstalled */
static VOID DispatcherStopped(FSP_FILE_SYSTEM *fs, BOOLEAN normally)
{
	if (! normally)
		SetEvent(mount_of(fs)->stop);
}

static FSP_FILE_SYSTEM_INTERFACE interface = {
	.GetVolumeInfo = GetVolumeInfo,
	.GetSecurityByName = GetSecurityByName,
	.Open = Open,
	.Overwrite = Overwrite,
	.Cleanup = Cleanup,
	.Close = Close,
	.Read = Read,
	.Write = Write,
	.Flush = Flush,
	.GetFileInfo = GetFileInfo,
	.SetBasicInfo = SetBasicInfo,
	.SetFileSize = SetFileSize,
	.CanDelete = CanDelete,
	.Rename = Rename,
	.GetSecurity = GetSecurity,
	.SetSecurity = SetSecurity,
	.ReadDirectory = ReadDirectory,
	.ResolveReparsePoints = ResolveReparsePoints,
	.GetReparsePoint = GetReparsePoint,
	.SetReparsePoint = SetReparsePoint,
	.DeleteReparsePoint = DeleteReparsePoint,
	.Control = Control,
	.CreateEx = CreateEx,
	.GetEa = GetEa,
	.SetEa = SetEa,
	.DispatcherStopped = DispatcherStopped,
};

/* Owned by whoever runs the mount; everyone may use the files, as LTFS records no permissions */
static NTSTATUS make_security(struct mount *m)
{
	HANDLE token;
	BYTE buf[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
	DWORD n;
	LPWSTR sid = nullptr;
	wchar_t sddl[256];
	BOOL ok;

	if (! OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
		return FspNtStatusFromWin32(GetLastError());
	ok = GetTokenInformation(token, TokenUser, buf, sizeof(buf), &n) &&
		ConvertSidToStringSidW(((TOKEN_USER *)buf)->User.Sid, &sid);
	CloseHandle(token);
	if (! ok)
		return FspNtStatusFromWin32(GetLastError());
	swprintf(sddl, ARRAYSIZE(sddl), L"O:%sG:%sD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;WD)", sid, sid);
	LocalFree(sid);
	if (! ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1,
		&m->security, &m->security_size))
		return FspNtStatusFromWin32(GetLastError());
	return STATUS_SUCCESS;
}

NTSTATUS fs_create(struct mount *m)
{
	FSP_FSCTL_VOLUME_PARAMS params = { 0 };
	const char *uuid = m->vol->label->vol_uuid;
	wchar_t mountpoint[MAX_PATH];
	PWSTR point = nullptr;
	NTSTATUS status;
	uint32_t blocksize = m->vol->label->blocksize;

	status = make_security(m);
	if (! NT_SUCCESS(status))
		return status;

	params.Version = sizeof(FSP_FSCTL_VOLUME_PARAMS);
	params.SectorSize = 512;
	params.SectorsPerAllocationUnit = (UINT16)(blocksize >= 512 && blocksize / 512 <= USHRT_MAX ?
		blocksize / 512 : 1);
	params.MaxComponentLength = LTFS_FILENAME_MAX;
	params.VolumeCreationTime = to_filetime(&m->vol->label->format_time);
	/* The volume serial: the first 8 hex digits of the LTFS volume UUID */
	params.VolumeSerialNumber = strtoul(uuid, nullptr, 16);
	params.FileInfoTimeout = 1000;
	params.VolumeInfoTimeoutValid = 1;
	params.VolumeInfoTimeout = 1000;
	/* Attribute values follow the cartridge in the drive, so never cache them */
	params.EaTimeoutValid = 1;
	params.EaTimeout = 0;
	params.CaseSensitiveSearch = 0;
	params.CasePreservedNames = 1;
	params.UnicodeOnDisk = 1;
	params.PersistentAcls = 1;
	params.ReparsePoints = 1;
	params.ExtendedAttributes = 1;
	params.CasePreservedExtendedAttributes = 1;
	params.DeviceControl = 1;
	params.PostCleanupWhenModifiedOnly = 1;
	params.UmFileContextIsUserContext2 = 1; /* a context per open handle */
	params.ReadOnlyVolume = m->vol_readonly;
	wcscpy_s(params.FileSystemName, ARRAYSIZE(params.FileSystemName), L"LTFS");

	status = FspFileSystemCreate(L"" FSP_FSCTL_DISK_DEVICE_NAME, &params, &interface, &m->fs);
	if (! NT_SUCCESS(status))
		return status;
	m->fs->UserContext = m;
	if (m->debug)
		FspFileSystemSetDebugLog(m->fs, UINT32_MAX);

	if (strcmp(m->mountpoint, "*")) {
		if (! MultiByteToWideChar(CP_UTF8, 0, m->mountpoint, -1, mountpoint, MAX_PATH)) {
			fs_delete(m);
			return STATUS_OBJECT_NAME_INVALID;
		}
		point = mountpoint;
	}
	status = FspFileSystemSetMountPoint(m->fs, point);
	if (NT_SUCCESS(status))
		status = FspFileSystemStartDispatcher(m->fs, 0);
	if (! NT_SUCCESS(status)) {
		fs_delete(m);
		return status;
	}

	/* A drive letter mount ("T:" or "\\.\T:"); a directory mount has none */
	point = FspFileSystemMountPoint(m->fs);
	if (! wcsncmp(point, L"\\\\.\\", 4))
		point += 4;
	m->drive_letter = (iswalpha(point[0]) && point[1] == L':' && ! point[2]) ? towupper(point[0]) : 0;
	return STATUS_SUCCESS;
}

void fs_delete(struct mount *m)
{
	if (m->fs) {
		FspFileSystemStopDispatcher(m->fs);
		FspFileSystemDelete(m->fs);
		m->fs = nullptr;
	}
	if (m->security) {
		LocalFree(m->security);
		m->security = nullptr;
	}
}
