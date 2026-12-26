// SPDX-License-Identifier: GPL-2.0-only
/* Two capture paths share CAMSV4/DIP. Only 3A metadata goes to redmiaiq. */
#include <linux/dma-buf.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <media/v4l2-event.h>
#include <media/v4l2-ioctl.h>
#include <media/videobuf2-dma-contig.h>
#include <media/videobuf2-vmalloc.h>

#include "redmi-camera.h"

struct redmi_buffer {
	struct vb2_v4l2_buffer vb;
	struct list_head link;
	struct redmi_isp_params *snapshot;
	struct dma_buf *pin;
};

static struct redmi_buffer *to_buf(struct vb2_buffer *vb)
{
	return container_of(to_vb2_v4l2_buffer(vb), struct redmi_buffer, vb);
}

static const char * const names[] = {
	[REAR] = "Redmi Pad Rear GC08A3",
	[FRONT] = "Redmi Pad Front HI846",
	[STATS] = "Redmi ISP6s 3A statistics",
	[PARAMS] = "Redmi ISP6s parameters",
};

static const u32 formats[] = {
	[REAR] = V4L2_PIX_FMT_YUYV, [FRONT] = V4L2_PIX_FMT_YUYV,
	[STATS] = V4L2_META_FMT_REDMI_STATS, [PARAMS] = V4L2_META_FMT_REDMI_PARAMS,
};

static const u32 sizes[] = {
	[REAR] = REDMI_BYTES, [FRONT] = REDMI_BYTES,
	[STATS] = sizeof(struct redmi_isp_stats), [PARAMS] = sizeof(struct redmi_isp_params),
};

static int get_auto(struct v4l2_ctrl *ctrl)
{
	struct redmi_node *node = container_of(ctrl->handler, struct redmi_node, ctrls);
	const struct redmi_isp_settings *s = &node->actual;

	if (!s->version)
		return 0;
	switch (ctrl->id) {
	case V4L2_CID_EXPOSURE_AUTO:
		node->exposure->val = s->exposure;
		node->analogue->val = s->analogue;
		node->digital->val = s->digital;
		break;
	case V4L2_CID_AUTO_WHITE_BALANCE:
		node->red->val = s->red;
		node->blue->val = s->blue;
		break;
	case V4L2_CID_FOCUS_AUTO:
		node->focus->val = s->focus;
		break;
	}
	return 0;
}

static const struct v4l2_ctrl_ops ctrl_ops = {
	.g_volatile_ctrl = get_auto,
};

static int controls_init(struct redmi_node *node)
{
	struct v4l2_ctrl_handler *h = &node->ctrls;
	bool front = node->path == FRONT;

	v4l2_ctrl_handler_init(h, 12);
	node->ae = v4l2_ctrl_new_std_menu(h, &ctrl_ops, V4L2_CID_EXPOSURE_AUTO,
					  V4L2_EXPOSURE_MANUAL, 0, V4L2_EXPOSURE_AUTO);
	node->exposure = v4l2_ctrl_new_std(h, &ctrl_ops, V4L2_CID_EXPOSURE,
					   front ? 6 : 2, front ? 2520 : 2532, 1,
					   front ? 758 : 769);
	node->analogue = v4l2_ctrl_new_std(h, &ctrl_ops, V4L2_CID_ANALOGUE_GAIN,
					   64, 1024, front ? 4 : 1, 64);
	node->digital = v4l2_ctrl_new_std(h, &ctrl_ops, V4L2_CID_DIGITAL_GAIN,
					  1024, 2560, 1, front ? 1080 : 1096);
	node->awb = v4l2_ctrl_new_std(h, &ctrl_ops, V4L2_CID_AUTO_WHITE_BALANCE, 0, 1, 1, 1);
	node->red = v4l2_ctrl_new_std(h, &ctrl_ops, V4L2_CID_RED_BALANCE,
				      256, 2048, 1, front ? 1038 : 776);
	node->blue = v4l2_ctrl_new_std(h, &ctrl_ops, V4L2_CID_BLUE_BALANCE,
				       256, 2048, 1, front ? 1058 : 886);
	if (!front) {
		node->af = v4l2_ctrl_new_std(h, &ctrl_ops, V4L2_CID_FOCUS_AUTO, 0, 1, 1, 1);
		node->focus = v4l2_ctrl_new_std(h, &ctrl_ops, V4L2_CID_FOCUS_ABSOLUTE,
						214, 420, 1, 214);
	}
	v4l2_ctrl_new_std_menu(h, NULL, V4L2_CID_CAMERA_ORIENTATION,
			       V4L2_CAMERA_ORIENTATION_EXTERNAL, 0,
			       front ? V4L2_CAMERA_ORIENTATION_FRONT : V4L2_CAMERA_ORIENTATION_BACK);
	v4l2_ctrl_new_std(h, NULL, V4L2_CID_CAMERA_SENSOR_ROTATION, 0, 0, 1, 0);
	if (h->error)
		return h->error;
	v4l2_ctrl_auto_cluster(4, &node->ae, V4L2_EXPOSURE_MANUAL, true);
	v4l2_ctrl_auto_cluster(3, &node->awb, 0, true);
	if (!front)
		v4l2_ctrl_auto_cluster(2, &node->af, 0, true);
	return 0;
}

/* User controls take precedence over the corresponding 3A loops. */
static u32 apply_controls(struct redmi_node *node, struct redmi_isp_settings *s)
{
	u32 flags = 0;

	guard(mutex)(node->ctrls.lock);
	if (node->ae->cur.val == V4L2_EXPOSURE_AUTO) {
		flags |= REDMI_AE_AUTO;
	} else {
		s->exposure = node->exposure->cur.val;
		s->analogue = node->analogue->cur.val;
		s->digital = node->digital->cur.val;
	}
	if (node->awb->cur.val) {
		flags |= REDMI_AWB_AUTO;
	} else {
		s->red = node->red->cur.val;
		s->green = 512;
		s->blue = node->blue->cur.val;
	}
	if (node->af) {
		if (node->af->cur.val)
			flags |= REDMI_AF_AUTO;
		else
			s->focus = node->focus->cur.val;
	}
	node->actual = *s;
	return flags;
}

static int setup(struct vb2_queue *q, unsigned int *count, unsigned int *planes,
		 unsigned int bytes[], struct device *alloc[])
{
	struct redmi_node *node = vb2_get_drv_priv(q);

	if (*planes)
		return *planes == 1 && bytes[0] >= sizes[node->path] ? 0 : -EINVAL;
	*planes = 1;
	bytes[0] = sizes[node->path];
	return 0;
}

static int buf_init(struct vb2_buffer *vb)
{
	struct redmi_node *node = vb2_get_drv_priv(vb->vb2_queue);
	struct redmi_buffer *buf = to_buf(vb);

	if (node->path == PARAMS) {
		buf->snapshot = kvmalloc_obj(*buf->snapshot);
		if (!buf->snapshot)
			return -ENOMEM;
	}
	return 0;
}

static void buf_cleanup(struct vb2_buffer *vb)
{
	struct redmi_buffer *buf = to_buf(vb);

	kvfree(buf->snapshot);
	if (buf->pin)
		dma_buf_put(buf->pin);
}

static int prepare(struct vb2_buffer *vb)
{
	struct redmi_node *node = vb2_get_drv_priv(vb->vb2_queue);
	struct redmi_buffer *buf = to_buf(vb);
	unsigned int bytes = sizes[node->path];

	if (vb2_plane_size(vb, 0) < bytes)
		return -EINVAL;
	if (node->path == PARAMS) {
		if (vb2_get_plane_payload(vb, 0) != bytes)
			return -EINVAL;
		/* Never validate an MMAP buffer and re-read it later. */
		memcpy(buf->snapshot, vb2_plane_vaddr(vb, 0), bytes);
		if (!redmi_valid_params(buf->snapshot))
			return -ERANGE;
	} else if (node->path < STATS) {
		if (!redmi_dma_valid(vb2_dma_contig_plane_dma_addr(vb, 0), bytes))
			return -ERANGE;
		/* Reserve a reference before arming IMG3O, even under memory
		 * pressure. It may outlive this queue after a fatal bus fault.
		 */
		if (!buf->pin) {
			buf->pin = vb->vb2_queue->mem_ops->get_dmabuf(vb,
						vb->planes[0].mem_priv, O_RDWR);
			if (IS_ERR_OR_NULL(buf->pin)) {
				buf->pin = NULL;
				return -ENOMEM;
			}
		}
	}
	vb2_set_plane_payload(vb, 0, bytes);
	return 0;
}

static void finish(struct redmi_buffer *buf, u32 seq, u64 ts, int ret)
{
	buf->vb.sequence = seq;
	buf->vb.field = V4L2_FIELD_NONE;
	buf->vb.vb2_buf.timestamp = ts;
	vb2_buffer_done(&buf->vb.vb2_buf, ret ? VB2_BUF_STATE_ERROR : VB2_BUF_STATE_DONE);
}

static void enqueue(struct vb2_buffer *vb)
{
	struct redmi_node *node = vb2_get_drv_priv(vb->vb2_queue);
	struct redmi_camera *cam = node->cam;
	struct redmi_buffer *buf = to_buf(vb);

	guard(mutex)(&cam->buffers);
	if (node->path == PARAMS) {
		const struct redmi_isp_settings *s = &buf->snapshot->settings;
		bool valid = cam->active && cam->stream == s->stream &&
			     cam->active->path == s->slot &&
			     (u32)(cam->sequence - s->sequence) <= 4;

		/* Only the most recent decision for the active session matters. */
		if (valid) {
			cam->next = *buf->snapshot;
			cam->pending = true;
		}
		finish(buf, s->sequence, ktime_get_ns(), !valid);
		return;
	}
	list_add_tail(&buf->link, &node->buffers);
}

static struct redmi_buffer *pop(struct redmi_node *node)
{
	struct redmi_buffer *buf;

	lockdep_assert_held(&node->cam->buffers);
	buf = list_first_entry_or_null(&node->buffers, struct redmi_buffer, link);
	if (buf)
		list_del(&buf->link);
	return buf;
}

static void drain(struct redmi_node *node, enum vb2_buffer_state state)
{
	struct redmi_buffer *buf;

	guard(mutex)(&node->cam->buffers);
	while ((buf = pop(node)))
		vb2_buffer_done(&buf->vb.vb2_buf, state);
}

static void publish(struct redmi_camera *cam, const struct redmi_isp_stats *stats, u64 ts)
{
	struct redmi_buffer *buf;

	guard(mutex)(&cam->buffers);
	buf = pop(&cam->nodes[STATS]);
	if (buf) {
		memcpy(vb2_plane_vaddr(&buf->vb.vb2_buf, 0), stats, sizeof(*stats));
		finish(buf, stats->frame, ts, 0);
	}
	cam->sequence++;
}

static int process_frame(struct redmi_camera *cam)
{
	struct redmi_isp_stats *stats = &cam->stats;
	struct redmi_buffer *image;
	struct redmi_isp_settings *s = &cam->params.settings;
	u32 seq = cam->sequence;
	u64 ts;
	int ret;

	ret = redmi_hw_wait(cam, seq);
	if (ret || kthread_should_stop())
		return ret;
	ts = ktime_get_ns();
	scoped_guard(mutex, &cam->buffers) {
		if (cam->pending) {
			cam->params = cam->next;
			cam->pending = false;
			cam->applied = true;
		}
		image = pop(cam->active);
	}
	memset(stats, 0, offsetof(struct redmi_isp_stats, calibration));
	stats->flags = apply_controls(cam->active, s);
	ret = redmi_sensor_adjust(cam->sensors, &cam->programmed, s);
	if (ret)
		goto out;
	cam->programmed = *s;
	if (cam->applied)
		stats->flags |= REDMI_APPLIED;
	stats->settings = *s;
	stats->settings.digital = cam->digital_delay[seq & 1];
	cam->digital_delay[seq & 1] = s->digital;
	stats->frame = seq;
	if (image) {
		dma_addr_t dst = vb2_dma_contig_plane_dma_addr(&image->vb.vb2_buf, 0);

		ret = redmi_hw_process(cam, dst, stats->settings.digital);
		if (redmi_hw_quarantined(cam))
			image->pin = NULL;
		if (ret)
			goto out;
	}
	redmi_hw_meter(cam, stats);
	publish(cam, stats, ts);
out:
	if (image)
		finish(image, seq, ts, ret);
	return ret;
}

static int capture(void *data)
{
	struct redmi_camera *cam = data;
	int ret;

	while (!kthread_should_stop()) {
		ret = process_frame(cam);
		if (ret && !kthread_should_stop()) {
			dev_err(cam->dev, "stream %u frame %u failed: %d\n",
				cam->stream, cam->sequence, ret);
			redmi_hw_stop(cam);
			vb2_queue_error(&cam->active->queue);
			return ret;
		}
	}
	return 0;
}

static void clear_route(struct redmi_camera *cam)
{
	guard(mutex)(&cam->buffers);
	cam->active = NULL;
	cam->pending = false;
	cam->applied = false;
}

static int start(struct vb2_queue *q, unsigned int count)
{
	struct redmi_node *node = vb2_get_drv_priv(q);
	struct redmi_camera *cam = node->cam;
	int ret;

	if (node->path >= STATS)
		return 0;
	guard(mutex)(&cam->route);
	if (cam->active || !cam->ready) {
		ret = -EBUSY;
		goto fail;
	}
	ret = video_device_pipeline_start(&node->vdev, &cam->pipe);
	if (ret)
		goto fail;
	scoped_guard(mutex, &cam->buffers) {
		cam->stream = (cam->stream + 1) ?: 1;
		cam->sequence = 0;
		cam->active = node;
	}
	redmi_defaults(cam);
	apply_controls(node, &cam->params.settings);
	cam->digital_delay[0] = cam->digital_delay[1] = cam->params.settings.digital;
	ret = redmi_hw_start(cam);
	if (ret)
		goto pipeline;
	cam->thread = kthread_create(capture, cam, "yun-isp/%u", node->path);
	if (IS_ERR(cam->thread)) {
		ret = PTR_ERR(cam->thread);
		redmi_hw_stop(cam);
		goto pipeline;
	}
	get_task_struct(cam->thread);
	wake_up_process(cam->thread);
	return 0;
pipeline:
	clear_route(cam);
	video_device_pipeline_stop(&node->vdev);
fail:
	drain(node, VB2_BUF_STATE_QUEUED);
	return ret;
}

static void stop(struct vb2_queue *q)
{
	struct redmi_node *node = vb2_get_drv_priv(q);
	struct redmi_camera *cam = node->cam;

	if (node->path < STATS) {
		guard(mutex)(&cam->route);
		kthread_stop_put(cam->thread);
		redmi_hw_stop(cam);
		clear_route(cam);
		video_device_pipeline_stop(&node->vdev);
	}
	drain(node, VB2_BUF_STATE_ERROR);
}

static const struct vb2_ops queue_ops = {
	.queue_setup = setup,
	.buf_init = buf_init,
	.buf_cleanup = buf_cleanup,
	.buf_prepare = prepare,
	.buf_queue = enqueue,
	.start_streaming = start,
	.stop_streaming = stop,
};

static int query(struct file *file, void *fh, struct v4l2_capability *cap)
{
	struct redmi_node *node = video_drvdata(file);

	strscpy(cap->driver, "mt6789-isp6s", sizeof(cap->driver));
	strscpy(cap->card, names[node->path], sizeof(cap->card));
	strscpy(cap->bus_info, node->cam->media.bus_info, sizeof(cap->bus_info));
	return 0;
}

static int enum_fmt(struct file *file, void *fh, struct v4l2_fmtdesc *fmt)
{
	struct redmi_node *node = video_drvdata(file);

	if (fmt->index || fmt->type != node->queue.type)
		return -EINVAL;
	fmt->pixelformat = formats[node->path];
	if (node->path >= STATS)
		strscpy(fmt->description, names[node->path], sizeof(fmt->description));
	return 0;
}

static int get_fmt(struct file *file, void *fh, struct v4l2_format *fmt)
{
	struct redmi_node *node = video_drvdata(file);

	if (fmt->type != node->queue.type)
		return -EINVAL;
	if (node->path < STATS) {
		fmt->fmt.pix = (struct v4l2_pix_format) {
			.width = REDMI_WIDTH, .height = REDMI_HEIGHT,
			.pixelformat = V4L2_PIX_FMT_YUYV, .field = V4L2_FIELD_NONE,
			.bytesperline = 2 * REDMI_WIDTH, .sizeimage = REDMI_BYTES,
			.colorspace = V4L2_COLORSPACE_SMPTE170M,
		};
	} else {
		fmt->fmt.meta = (struct v4l2_meta_format) {
			.dataformat = formats[node->path], .buffersize = sizes[node->path],
		};
	}
	return 0;
}

static int set_fmt(struct file *file, void *fh, struct v4l2_format *fmt)
{
	struct redmi_node *node = video_drvdata(file);

	if (vb2_is_busy(&node->queue))
		return -EBUSY;
	return get_fmt(file, fh, fmt);
}

static int frame_sizes(struct file *file, void *fh, struct v4l2_frmsizeenum *s)
{
	if (s->index || s->pixel_format != V4L2_PIX_FMT_YUYV)
		return -EINVAL;
	s->type = V4L2_FRMSIZE_TYPE_DISCRETE;
	s->discrete.width = REDMI_WIDTH;
	s->discrete.height = REDMI_HEIGHT;
	return 0;
}

static int intervals(struct file *file, void *fh, struct v4l2_frmivalenum *i)
{
	if (i->index || i->pixel_format != V4L2_PIX_FMT_YUYV ||
	    i->width != REDMI_WIDTH || i->height != REDMI_HEIGHT)
		return -EINVAL;
	i->type = V4L2_FRMIVAL_TYPE_DISCRETE;
	i->discrete = (struct v4l2_fract){ 1, 30 };
	return 0;
}

static int params(struct file *file, void *fh, struct v4l2_streamparm *p)
{
	p->parm.capture = (struct v4l2_captureparm) {
		.capability = V4L2_CAP_TIMEPERFRAME, .timeperframe = { 1, 30 },
		.readbuffers = 2,
	};
	return 0;
}

static int inputs(struct file *file, void *fh, struct v4l2_input *input)
{
	if (input->index)
		return -EINVAL;
	input->type = V4L2_INPUT_TYPE_CAMERA;
	strscpy(input->name, video_devdata(file)->name, sizeof(input->name));
	return 0;
}

static int get_input(struct file *file, void *fh, unsigned int *i)
{
	*i = 0;
	return 0;
}

static int set_input(struct file *file, void *fh, unsigned int i)
{
	return i ? -EINVAL : 0;
}

static const struct v4l2_ioctl_ops ioctls = {
	.vidioc_querycap = query,
	.vidioc_enum_fmt_vid_cap = enum_fmt,
	.vidioc_g_fmt_vid_cap = get_fmt, .vidioc_s_fmt_vid_cap = set_fmt,
	.vidioc_try_fmt_vid_cap = get_fmt,
	.vidioc_enum_fmt_meta_cap = enum_fmt,
	.vidioc_g_fmt_meta_cap = get_fmt, .vidioc_s_fmt_meta_cap = set_fmt,
	.vidioc_try_fmt_meta_cap = get_fmt,
	.vidioc_enum_fmt_meta_out = enum_fmt,
	.vidioc_g_fmt_meta_out = get_fmt, .vidioc_s_fmt_meta_out = set_fmt,
	.vidioc_try_fmt_meta_out = get_fmt,
	.vidioc_enum_framesizes = frame_sizes, .vidioc_enum_frameintervals = intervals,
	.vidioc_g_parm = params, .vidioc_s_parm = params,
	.vidioc_enum_input = inputs, .vidioc_g_input = get_input, .vidioc_s_input = set_input,
	.vidioc_expbuf = vb2_ioctl_expbuf,
	.vidioc_reqbufs = vb2_ioctl_reqbufs, .vidioc_querybuf = vb2_ioctl_querybuf,
	.vidioc_create_bufs = vb2_ioctl_create_bufs, .vidioc_prepare_buf = vb2_ioctl_prepare_buf,
	.vidioc_qbuf = vb2_ioctl_qbuf, .vidioc_dqbuf = vb2_ioctl_dqbuf,
	.vidioc_streamon = vb2_ioctl_streamon, .vidioc_streamoff = vb2_ioctl_streamoff,
	.vidioc_subscribe_event = v4l2_ctrl_subscribe_event,
	.vidioc_unsubscribe_event = v4l2_event_unsubscribe,
};

static const struct v4l2_file_operations fops = {
	.owner = THIS_MODULE, .open = v4l2_fh_open, .release = vb2_fop_release,
	.read = vb2_fop_read,
	.poll = vb2_fop_poll, .mmap = vb2_fop_mmap, .unlocked_ioctl = video_ioctl2,
};

static int add_node(struct redmi_camera *cam, enum redmi_path path)
{
	struct redmi_node *node = &cam->nodes[path];
	struct video_device *v = &node->vdev;
	struct vb2_queue *q = &node->queue;
	bool image = path < STATS;
	int ret;

	node->cam = cam;
	node->path = path;
	mutex_init(&node->lock);
	INIT_LIST_HEAD(&node->buffers);
	q->type = image ? V4L2_BUF_TYPE_VIDEO_CAPTURE :
		  path == STATS ? V4L2_BUF_TYPE_META_CAPTURE : V4L2_BUF_TYPE_META_OUTPUT;
	q->io_modes = VB2_MMAP;
	if (path != PARAMS)
		q->io_modes |= VB2_READ;
	q->drv_priv = node;
	q->buf_struct_size = sizeof(struct redmi_buffer);
	q->ops = &queue_ops;
	q->mem_ops = image ? &vb2_dma_contig_memops : &vb2_vmalloc_memops;
	q->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC;
	q->lock = &node->lock;
	q->dev = cam->dip;
	q->min_reqbufs_allocation = image ? 2 : 1;
	ret = vb2_queue_init(q);
	if (ret)
		return ret;
	strscpy(v->name, names[path], sizeof(v->name));
	video_set_drvdata(v, node);
	v->v4l2_dev = &cam->v4l2;
	v->fops = &fops;
	v->ioctl_ops = &ioctls;
	v->release = video_device_release_empty;
	v->lock = &node->lock;
	v->queue = q;
	v->vfl_dir = path == PARAMS ? VFL_DIR_TX : VFL_DIR_RX;
	v->device_caps = V4L2_CAP_STREAMING;
	if (path != PARAMS)
		v->device_caps |= V4L2_CAP_READWRITE;
	if (image) {
		ret = controls_init(node);
		if (ret)
			goto fail;
		v->ctrl_handler = &node->ctrls;
		v->device_caps |= V4L2_CAP_VIDEO_CAPTURE;
		/* Distinct physical parents keep both PipeWire sources unique. */
		v->dev_parent = redmi_sensor_dev(cam->sensors, path == REAR ? GC08A3 : HI846);
	} else {
		v->device_caps |= path == STATS ? V4L2_CAP_META_CAPTURE : V4L2_CAP_META_OUTPUT;
		v->device_caps |= V4L2_CAP_IO_MC;
		v4l2_disable_ioctl(v, VIDIOC_G_PARM);
		v4l2_disable_ioctl(v, VIDIOC_S_PARM);
		v->dev_parent = cam->dip;
	}
	node->pad.flags = path == PARAMS ? MEDIA_PAD_FL_SOURCE : MEDIA_PAD_FL_SINK;
	ret = media_entity_pads_init(&v->entity, 1, &node->pad);
	if (ret)
		goto fail;
	ret = video_register_device(v, VFL_TYPE_VIDEO, -1);
	if (!ret)
		return 0;
	media_entity_cleanup(&v->entity);
fail:
	if (image)
		v4l2_ctrl_handler_free(&node->ctrls);
	vb2_queue_release(q);
	return ret;
}

void redmi_unregister_video(struct redmi_camera *cam)
{
	int i;

	for (i = NUM_PATHS - 1; i >= 0; i--) {
		struct redmi_node *node = &cam->nodes[i];

		if (!video_is_registered(&node->vdev))
			continue;
		vb2_video_unregister_device(&node->vdev);
		media_entity_cleanup(&node->vdev.entity);
		if (i < STATS)
			v4l2_ctrl_handler_free(&node->ctrls);
	}
}

int redmi_register_video(struct redmi_camera *cam)
{
	int ret, i;

	for (i = 0; i < NUM_PATHS; i++) {
		ret = add_node(cam, i);
		if (ret) {
			redmi_unregister_video(cam);
			return ret;
		}
	}
	return 0;
}
