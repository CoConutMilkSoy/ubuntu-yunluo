// SPDX-License-Identifier: GPL-3.0-only
/* Metadata queues only. PipeWire or the application owns the capture nodes. */
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "aiq.h"

static int retry_ioctl(int fd, unsigned long request, void *arg)
{
	int ret;

	do {
		ret = ioctl(fd, request, arg);
	} while (ret < 0 && errno == EINTR);
	return ret < 0 ? -errno : 0;
}

static int find_device(enum v4l2_buf_type type, unsigned fourcc, size_t size)
{
	glob_t paths = {};
	const unsigned cap = type == V4L2_BUF_TYPE_META_CAPTURE ?
			     V4L2_CAP_META_CAPTURE : V4L2_CAP_META_OUTPUT;
	int found = -ENODEV;

	if (glob("/sys/class/video4linux/video[0-9]*/name", 0, NULL, &paths))
		return -ENODEV;
	for (size_t i = 0; i < paths.gl_pathc; i++) {
		char name[64], path[64];
		FILE *f = fopen(paths.gl_pathv[i], "re");
		if (!f)
			continue;
		bool match = fgets(name, sizeof(name), f) && !strncmp(name, "Redmi ISP6s ", 12);
		fclose(f);
		if (!match)
			continue;

		unsigned id;
		if (sscanf(paths.gl_pathv[i], "/sys/class/video4linux/video%u/name", &id) != 1)
			continue;
		snprintf(path, sizeof(path), "/dev/video%u", id);
		int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) {
			found = -errno;
			continue;
		}
		struct v4l2_capability c = {};
		struct v4l2_format fmt = { .type = type };
		if (retry_ioctl(fd, VIDIOC_QUERYCAP, &c) == 0 &&
		    !strcmp((char *)c.driver, "mt6789-isp6s") && (c.device_caps & cap)) {
			if (retry_ioctl(fd, VIDIOC_G_FMT, &fmt) == 0 &&
			    fmt.fmt.meta.dataformat == fourcc && fmt.fmt.meta.buffersize == size) {
				found = fd;
				break;
			}
			found = -EPROTO;
		}
		close(fd);
	}
	globfree(&paths);
	return found;
}

static struct v4l2_buffer buffer(const struct meta_queue *q, unsigned index)
{
	return (struct v4l2_buffer){ .type = q->type, .memory = V4L2_MEMORY_MMAP, .index = index };
}

void meta_close(struct meta_queue *q)
{
	if (q->fd < 0)
		return;
	if (q->streaming)
		retry_ioctl(q->fd, VIDIOC_STREAMOFF, &q->type);
	for (unsigned i = 0; i < q->count; i++)
		munmap(q->maps[i].addr, q->maps[i].len);
	close(q->fd);
	q->fd = -1;
}

int meta_open(struct meta_queue *q, enum v4l2_buf_type type)
{
	bool capture = type == V4L2_BUF_TYPE_META_CAPTURE;
	unsigned fourcc = capture ? V4L2_META_FMT_REDMI_STATS : V4L2_META_FMT_REDMI_PARAMS;
	struct v4l2_requestbuffers req = {
		.count = 3, .type = type, .memory = V4L2_MEMORY_MMAP,
	};

	*q = (struct meta_queue){ .type = type, .fd = -1 };
	q->size = capture ? sizeof(struct redmi_isp_stats) : sizeof(struct redmi_isp_params);
	q->fd = find_device(type, fourcc, q->size);
	if (q->fd < 0)
		return q->fd;
	int ret = retry_ioctl(q->fd, VIDIOC_REQBUFS, &req);
	if (ret)
		goto fail;
	if (!req.count || req.count > ARRAY_LEN(q->maps)) {
		ret = -EINVAL;
		goto fail;
	}
	for (unsigned i = 0; i < req.count; i++) {
		struct v4l2_buffer b = buffer(q, i);
		struct plane *p = &q->maps[i];

		ret = retry_ioctl(q->fd, VIDIOC_QUERYBUF, &b);
		if (ret)
			goto fail;
		if (b.length < q->size) {
			ret = -EMSGSIZE;
			goto fail;
		}
		p->len = b.length;
		p->addr = mmap(NULL, p->len, PROT_READ | PROT_WRITE, MAP_SHARED, q->fd, b.m.offset);
		if (p->addr == MAP_FAILED) {
			ret = -errno;
			goto fail;
		}
		q->count++;
		if (capture) {
			ret = retry_ioctl(q->fd, VIDIOC_QBUF, &b);
			if (ret)
				goto fail;
		}
	}
	q->free = q->count;
	ret = retry_ioctl(q->fd, VIDIOC_STREAMON, &q->type);
	if (!ret) {
		q->streaming = true;
		return 0;
	}
fail:
	meta_close(q);
	return ret;
}

int meta_read(struct meta_queue *q, struct redmi_isp_stats *stats)
{
	struct v4l2_buffer b = buffer(q, 0);
	int ret = retry_ioctl(q->fd, VIDIOC_DQBUF, &b);

	if (ret)
		return ret;
	if (b.index >= q->count || (b.flags & V4L2_BUF_FLAG_ERROR) || b.bytesused != q->size)
		return -EIO;
	memcpy(stats, q->maps[b.index].addr, q->size);
	if (stats->settings.version != REDMI_ISP_ABI || stats->settings.slot >= SENSOR_COUNT ||
	    !stats->settings.stream || !stats->settings.green || !stats->samples)
		return -EPROTO;
	b = buffer(q, b.index);
	return retry_ioctl(q->fd, VIDIOC_QBUF, &b);
}

int meta_write(struct meta_queue *q, const struct redmi_isp_params *params)
{
	struct v4l2_buffer b = buffer(q, 0);

	if (q->free) {
		b.index = --q->free;
	} else {
		int ret = retry_ioctl(q->fd, VIDIOC_DQBUF, &b);
		if (ret)
			return ret;
		/* The old request may be stale after a front/rear switch. */
		if (b.index >= q->count)
			return -EIO;
		b = buffer(q, b.index);
	}
	memcpy(q->maps[b.index].addr, params, q->size);
	b.bytesused = q->size;
	return retry_ioctl(q->fd, VIDIOC_QBUF, &b);
}
