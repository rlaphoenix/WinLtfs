/*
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
 * Reading LTFS attributes from Windows programs.
 *
 * DeviceIoControl: read-only, fixed-size replies. Control code (0xC657 << 16) | (id << 2) reads
 * the attribute with that id (see attr_ioctl.h) into a 4096-byte reply; id 0x83B reads cartridge
 * memory (MAM) directly. Nothing here writes to the tape, and no arbitrary attribute names,
 * setters or file system changes are accepted.
 *
 * Extended attributes: the LTFS extended attributes of a file, and on the volume root the
 * volume attributes.
 */

#include "ltfs/ltfs.h"
#include "engine/attr_ioctl.h"
#include "engine/mam_ioctl.h"
#include "engine/ltfs_fsops.h"
#include "engine/errormap.h"
#include "engine/tape.h"

#define ATTR_IOCTL_DEVICE 0xC657     /* device type of the control codes */
#define ATTR_IOCTL_MAGIC 0x4c6e6957  /* "WinL" when read as little-endian bytes */

struct attr_ioctl_response {
	uint32_t magic;
	uint32_t version;
	int32_t status;             /* raw LTFS error, or 0 */
	uint32_t length;
	char volume_uuid[40];       /* binds separate replies to one mounted volume */
	char reserved[8];           /* v1: zero; v2: total length and byte offset */
	char value[4032];           /* v1: UTF-8; v2: raw MAM payload */
};
static_assert(sizeof(struct attr_ioctl_response) == 4096, "the reply is 4096 bytes");
static_assert(sizeof(struct mam_ioctl_request) == 16, "the MAM request is 16 bytes");

static int mam_ioctl_query(struct ltfs_volume *vol, const char *path,
	const struct mam_ioctl_request *request, struct attr_ioctl_response *response)
{
	unsigned char *raw;
	size_t received = 0, length = 0, size, count;
	uint32_t total;
	char uuid[36];
	int ret, status;

	if (strcmp(path, "/") || ! mam_ioctl_request_valid(request))
		return -EINVAL;
	if (! vol->device || ! vol->device->backend->read_mam)
		return -ENOTTY;
	memset(response, 0, sizeof(*response));
	response->magic = ATTR_IOCTL_MAGIC;
	response->version = 2;
	ret = ltfs_test_unit_ready(vol);
	if (ret < 0)
		return ret;
	size = mam_ioctl_alloc(request);
	raw = calloc(1, size);
	if (! raw)
		return -ENOMEM;
	ret = ltfs_get_volume_lock(false, vol);
	if (ret < 0) {
		free(raw);
		return ret;
	}
	if (! vol->label || ! vol->device) {
		releaseread_mrsw(&vol->lock);
		free(raw);
		return -EIO;
	}
	memcpy(uuid, vol->label->vol_uuid, sizeof(uuid));
	ret = tape_device_lock(vol->device);
	if (! ret) {
		ret = vol->device->backend->read_mam(vol->device->backend_data,
			request->partition, request->operation, request->attribute,
			raw, size, &received);
		if (NEED_REVAL(ret)) {
			tape_start_fence(vol->device);
			tape_device_unlock(vol->device);
			/* Revalidation consumes the volume lock; never publish old bytes. */
			ltfs_revalidate(false, vol);
			free(raw);
			return -EIO;
		}
		if (IS_UNEXPECTED_MOVE(ret))
			vol->reval = -LTFS_REVAL_FAILED;
		tape_device_unlock(vol->device);
	}
	releaseread_mrsw(&vol->lock);
	status = ret;
	if (! status)
		status = mam_ioctl_payload(raw, received, request, &length);

	/* Fail rather than answer if the cartridge changed while the drive was asked */
	ret = ltfs_test_unit_ready(vol);
	if (ret == 0)
		ret = ltfs_get_volume_lock(false, vol);
	if (ret < 0) {
		free(raw);
		return ret;
	}
	ret = ! vol->label || memcmp(uuid, vol->label->vol_uuid, sizeof(uuid));
	releaseread_mrsw(&vol->lock);
	if (ret) {
		free(raw);
		return -EIO;
	}
	memcpy(response->volume_uuid, uuid, sizeof(uuid));
	response->status = status;
	if (! status) {
		total = (uint32_t)length;
		memcpy(response->reserved, &total, sizeof(total));
		memcpy(response->reserved + 4, &request->offset, sizeof(request->offset));
		count = length - request->offset;
		if (count > sizeof(response->value))
			count = sizeof(response->value);
		memcpy(response->value, raw + 4 + request->offset, count);
		response->length = (uint32_t)count;
	}
	free(raw);
	return 0;
}

static int attr_ioctl_query(struct ltfs_volume *vol, const char *path, unsigned int id,
	struct attr_ioctl_response *response)
{
	const struct attr_ioctl *attribute = nullptr;
	ltfs_file_id fid;
	size_t i;
	int ret;

	for (i = 0; i < ATTR_IOCTL_COUNT; ++i)
		if (attr_ioctls[i].id == id)
			attribute = &attr_ioctls[i];
	if (! attribute)
		return -ENOTTY;

	memset(response, 0, sizeof(*response));
	response->magic = ATTR_IOCTL_MAGIC;
	response->version = 1;
	/* Same device handle as the mount; no tape movement unless the engine needs its normal
	 * media-change revalidation. Nothing is synchronized. */
	ret = ltfs_test_unit_ready(vol);
	if (ret < 0)
		return ret;
	ret = attribute->root && strcmp(path, "/") ? -LTFS_NO_XATTR :
		ltfs_fsops_getxattr(path, attribute->name, response->value,
			sizeof(response->value), &fid, vol);
	if (ret >= 0)
		response->length = ret;
	else {
		memset(response->value, 0, sizeof(response->value));
		response->status = ret;
	}

	/* Fail the entire observation after failed media revalidation, rather than presenting
	 * earlier values as a valid multi-attribute report. */
	ret = ltfs_test_unit_ready(vol);
	if (ret == 0)
		ret = ltfs_get_volume_lock(false, vol);
	if (ret < 0)
		return ret;
	if (vol->label)
		memcpy(response->volume_uuid, vol->label->vol_uuid, 36);
	releaseread_mrsw(&vol->lock);
	return 0;
}

NTSTATUS control_ioctl(struct mount *m, const char *path, UINT32 code, PVOID in, ULONG in_len,
	PVOID out, ULONG out_len, PULONG transferred)
{
	struct mam_ioctl_request request;
	unsigned int id = (code >> 2) & 0xfff;
	int ret;

	if (DEVICE_TYPE_FROM_CTL_CODE(code) != ATTR_IOCTL_DEVICE || METHOD_FROM_CTL_CODE(code) != METHOD_BUFFERED)
		return STATUS_INVALID_DEVICE_REQUEST;
	if (out_len < sizeof(struct attr_ioctl_response))
		return STATUS_BUFFER_TOO_SMALL;

	if (id == MAM_IOCTL_COMMAND) {
		if (in_len < sizeof(request))
			return STATUS_INVALID_PARAMETER;
		/* The input and output may be the same buffer */
		memcpy(&request, in, sizeof(request));
		ret = mam_ioctl_query(m->vol, path, &request, out);
	} else
		ret = attr_ioctl_query(m->vol, path, id, out);
	if (ret < 0)
		return errormap_ntstatus(ret);

	*transferred = sizeof(struct attr_ioctl_response);
	return STATUS_SUCCESS;
}

NTSTATUS control_get_ea(struct mount *m, const char *path, PFILE_FULL_EA_INFORMATION ea,
	ULONG length, PULONG transferred)
{
	union {
		FILE_FULL_EA_INFORMATION info;
		UINT8 buf[sizeof(FILE_FULL_EA_INFORMATION) + 255 + LTFS_MAX_XATTR_SIZE];
	} single;
	ltfs_file_id id;
	char *list = nullptr, *name;
	int size, ret;
	size_t len;

	/* Revalidate the mounted medium before publishing its root metadata */
	if (! strcmp(path, "/")) {
		ret = ltfs_test_unit_ready(m->vol);
		if (ret < 0)
			return errormap_ntstatus(ret);
	}

	size = ltfs_fsops_listxattr(path, nullptr, 0, &id, m->vol);
	if (size > 0) {
		list = malloc(size);
		if (! list)
			return STATUS_INSUFFICIENT_RESOURCES;
		size = ltfs_fsops_listxattr(path, list, size, &id, m->vol);
	}
	if (size < 0) {
		free(list);
		return errormap_ntstatus(size);
	}

	for (name = list; name && name < list + size; name += len + 1) {
		len = strlen(name);
		if (len > 255)
			continue;
		ret = ltfs_fsops_getxattr(path, name, single.info.EaName + len + 1, LTFS_MAX_XATTR_SIZE,
			&id, m->vol);
		if (ret < 0)
			continue; /* an attribute this tape or drive cannot answer is left out */
		single.info.NextEntryOffset = 0;
		single.info.Flags = 0;
		single.info.EaNameLength = (UCHAR)len;
		single.info.EaValueLength = (USHORT)ret;
		memcpy(single.info.EaName, name, len + 1);
		if (! FspFileSystemAddEa(&single.info, ea, length, transferred))
			break;
	}
	free(list);
	FspFileSystemAddEa(nullptr, ea, length, transferred);
	return STATUS_SUCCESS;
}

NTSTATUS control_set_ea(struct mount *m, const char *path, PFILE_FULL_EA_INFORMATION ea,
	ULONG length)
{
	PFILE_FULL_EA_INFORMATION end = (PFILE_FULL_EA_INFORMATION)((PUINT8)ea + length);
	char name[256];
	ltfs_file_id id;
	int ret;

	for (; ea < end; ea = (PFILE_FULL_EA_INFORMATION)((PUINT8)ea + ea->NextEntryOffset)) {
		memcpy(name, ea->EaName, ea->EaNameLength);
		name[ea->EaNameLength] = '\0';
		if (ea->EaValueLength) {
			ret = ltfs_fsops_setxattr(path, name, ea->EaName + ea->EaNameLength + 1,
				ea->EaValueLength, 0, &id, m->vol);
		} else {
			/* An empty value deletes the attribute */
			ret = ltfs_fsops_removexattr(path, name, &id, m->vol);
			if (ret == -LTFS_NO_XATTR)
				ret = 0;
		}
		if (ret < 0)
			return errormap_ntstatus(ret);
		if (! ea->NextEntryOffset)
			break;
	}
	return STATUS_SUCCESS;
}
