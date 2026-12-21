// SPDX-License-Identifier: GPL-2.0
/* One shared CAMSV path. Only the privileged ISP worker can submit frames. */
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <media/v4l2-device.h>
#include <media/v4l2-ioctl.h>
#include <media/videobuf2-v4l2.h>
#include <media/videobuf2-vmalloc.h>

#define WIDTH 1632
#define HEIGHT 1224
#define BYTES (WIDTH * HEIGHT * 2)
#define FORMAT V4L2_PIX_FMT_YUYV
struct camera {
	struct platform_device *pdev;
	struct v4l2_device v4l;
	struct video_device video;
	struct vb2_queue queue;
	struct mutex lock;
	struct list_head pending;
	u32 sequence;
};

struct frame {
	struct vb2_v4l2_buffer vb;
	struct list_head entry;
};

static struct camera cameras[2];
static DEFINE_MUTEX(route_lock);
static DECLARE_WAIT_QUEUE_HEAD(request);
static u32 route, generation;

static int setup(struct vb2_queue *q, unsigned int *count, unsigned int *planes,
		 unsigned int sizes[], struct device *alloc[])
{
	if (*planes)
		return *planes == 1 && sizes[0] >= BYTES ? 0 : -EINVAL;
	*planes = 1;
	sizes[0] = BYTES;
	return 0;
}

static int prepare(struct vb2_buffer *vb)
{
	if (vb2_plane_size(vb, 0) < BYTES)
		return -EINVAL;
	vb2_set_plane_payload(vb, 0, BYTES);
	return 0;
}

static void enqueue(struct vb2_buffer *vb)
{
	struct camera *c = vb2_get_drv_priv(vb->vb2_queue);
	struct frame *f = container_of(to_vb2_v4l2_buffer(vb), struct frame, vb);

	mutex_lock(&route_lock);
	list_add_tail(&f->entry, &c->pending);
	mutex_unlock(&route_lock);
}

static void drain(struct camera *c, enum vb2_buffer_state state)
{
	struct frame *f, *next;

	list_for_each_entry_safe(f, next, &c->pending, entry) {
		list_del(&f->entry);
		vb2_buffer_done(&f->vb.vb2_buf, state);
	}
}

static int start(struct vb2_queue *q, unsigned int count)
{
	struct camera *c = vb2_get_drv_priv(q);
	int rc = 0;

	mutex_lock(&route_lock);
	if (route) {
		drain(c, VB2_BUF_STATE_QUEUED);
		rc = -EBUSY;
	} else {
		c->sequence = 0;
		/* A new token prevents late frames crossing stream boundaries. */
		generation = (generation + 2) ?: 2;
		WRITE_ONCE(route, generation | (c == &cameras[1]));
		wake_up_interruptible(&request);
	}
	mutex_unlock(&route_lock);
	return rc;
}

static void stop(struct vb2_queue *q)
{
	struct camera *c = vb2_get_drv_priv(q);

	mutex_lock(&route_lock);
	WRITE_ONCE(route, 0);
	drain(c, VB2_BUF_STATE_ERROR);
	mutex_unlock(&route_lock);
}

static const struct vb2_ops ops = {
	.queue_setup = setup, .buf_prepare = prepare, .buf_queue = enqueue,
	.start_streaming = start, .stop_streaming = stop,
	.wait_prepare = vb2_ops_wait_prepare, .wait_finish = vb2_ops_wait_finish,
};

static ssize_t demand(struct file *file, char __user *buf, size_t len, loff_t *off)
{
	u32 token;
	int rc;

	if (len != sizeof(token))
		return -EINVAL;
	if (!(file->f_flags & O_NONBLOCK)) {
		rc = wait_event_interruptible(request, READ_ONCE(route));
		if (rc)
			return rc;
	}
	token = READ_ONCE(route);
	return copy_to_user(buf, &token, sizeof(token)) ? -EFAULT : sizeof(token);
}

static ssize_t submit(struct file *file, const char __user *buf, size_t len, loff_t *off)
{
	struct camera *c;
	struct frame *f;
	struct vb2_buffer *vb;
	u32 token;
	ssize_t rc = -EAGAIN;

	if (len != BYTES + sizeof(token))
		return -EINVAL;
	if (copy_from_user(&token, buf, sizeof(token)))
		return -EFAULT;
	mutex_lock(&route_lock);
	c = &cameras[token & 1];
	if (!route || token != route || list_empty(&c->pending))
		goto out;
	f = list_first_entry(&c->pending, struct frame, entry);
	vb = &f->vb.vb2_buf;
	if (copy_from_user(vb2_plane_vaddr(vb, 0), buf + sizeof(token), BYTES)) {
		rc = -EFAULT;
		goto out;
	}
	list_del(&f->entry);
	vb->timestamp = ktime_get_ns();
	f->vb.field = V4L2_FIELD_NONE;
	f->vb.sequence = c->sequence++;
	vb2_buffer_done(vb, VB2_BUF_STATE_DONE);
	rc = len;
out:
	mutex_unlock(&route_lock);
	return rc;
}

static const struct file_operations worker_ops = {
	.owner = THIS_MODULE, .read = demand, .write = submit, .llseek = no_llseek,
};
static struct miscdevice worker = {
	.minor = MISC_DYNAMIC_MINOR, .name = "yun-camera", .mode = 0600,
	.fops = &worker_ops,
};

static int query(struct file *file, void *fh, struct v4l2_capability *cap)
{
	struct camera *c = video_drvdata(file);

	strscpy(cap->driver, "yun_camera", sizeof(cap->driver));
	strscpy(cap->card, c->video.name, sizeof(cap->card));
	snprintf(cap->bus_info, sizeof(cap->bus_info), "platform:%s", dev_name(&c->pdev->dev));
	return 0;
}

static int formats(struct file *file, void *fh, struct v4l2_fmtdesc *d)
{
	if (d->index)
		return -EINVAL;
	d->pixelformat = FORMAT;
	return 0;
}

static int format(struct file *file, void *fh, struct v4l2_format *f)
{
	f->fmt.pix = (struct v4l2_pix_format) {
		.width = WIDTH, .height = HEIGHT, .pixelformat = FORMAT,
		.field = V4L2_FIELD_NONE, .bytesperline = WIDTH * 2,
		.sizeimage = BYTES, .colorspace = V4L2_COLORSPACE_SMPTE170M,
	};
	return 0;
}

static int sizes(struct file *file, void *fh, struct v4l2_frmsizeenum *s)
{
	if (s->index || s->pixel_format != FORMAT)
		return -EINVAL;
	s->type = V4L2_FRMSIZE_TYPE_DISCRETE;
	s->discrete.width = WIDTH;
	s->discrete.height = HEIGHT;
	return 0;
}

static int intervals(struct file *file, void *fh, struct v4l2_frmivalenum *i)
{
	if (i->index || i->pixel_format != FORMAT || i->width != WIDTH || i->height != HEIGHT)
		return -EINVAL;
	i->type = V4L2_FRMIVAL_TYPE_DISCRETE;
	i->discrete = (struct v4l2_fract){1, 30};
	return 0;
}

static int params(struct file *file, void *fh, struct v4l2_streamparm *p)
{
	p->parm.capture = (struct v4l2_captureparm) {
		.capability = V4L2_CAP_TIMEPERFRAME, .timeperframe = {1, 30},
		.readbuffers = 2,
	};
	return 0;
}

static int inputs(struct file *file, void *fh, struct v4l2_input *i)
{
	if (i->index)
		return -EINVAL;
	i->type = V4L2_INPUT_TYPE_CAMERA;
	strscpy(i->name, video_devdata(file)->name, sizeof(i->name));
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
	.vidioc_querycap = query, .vidioc_enum_fmt_vid_cap = formats,
	.vidioc_g_fmt_vid_cap = format, .vidioc_s_fmt_vid_cap = format,
	.vidioc_try_fmt_vid_cap = format, .vidioc_enum_framesizes = sizes,
	.vidioc_enum_frameintervals = intervals,
	.vidioc_g_parm = params, .vidioc_s_parm = params,
	.vidioc_enum_input = inputs, .vidioc_g_input = get_input, .vidioc_s_input = set_input,
	.vidioc_expbuf = vb2_ioctl_expbuf,
	.vidioc_reqbufs = vb2_ioctl_reqbufs, .vidioc_querybuf = vb2_ioctl_querybuf,
	.vidioc_qbuf = vb2_ioctl_qbuf, .vidioc_dqbuf = vb2_ioctl_dqbuf,
	.vidioc_streamon = vb2_ioctl_streamon, .vidioc_streamoff = vb2_ioctl_streamoff,
};

static const struct v4l2_file_operations fops = {
	.owner = THIS_MODULE, .open = v4l2_fh_open, .release = vb2_fop_release,
	.read = vb2_fop_read, .poll = vb2_fop_poll, .mmap = vb2_fop_mmap,
	.unlocked_ioctl = video_ioctl2,
};

static void remove_camera(struct camera *c)
{
	vb2_video_unregister_device(&c->video);
	v4l2_device_unregister(&c->v4l);
	platform_device_unregister(c->pdev);
}

static int add_camera(int id)
{
	struct camera *c = &cameras[id];
	struct video_device *v = &c->video;
	struct vb2_queue *q = &c->queue;
	int rc;

	mutex_init(&c->lock);
	INIT_LIST_HEAD(&c->pending);
	c->pdev = platform_device_register_simple("yun-camera", id, NULL, 0);
	if (IS_ERR(c->pdev))
		return PTR_ERR(c->pdev);
	strscpy(c->v4l.name, dev_name(&c->pdev->dev), sizeof(c->v4l.name));
	rc = v4l2_device_register(&c->pdev->dev, &c->v4l);
	if (rc)
		goto fail;
	q->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	q->io_modes = VB2_MMAP | VB2_READ;
	q->drv_priv = c;
	q->buf_struct_size = sizeof(struct frame);
	q->ops = &ops;
	q->mem_ops = &vb2_vmalloc_memops;
	q->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC;
	q->lock = &c->lock;
	q->dev = &c->pdev->dev;
	rc = vb2_queue_init(q);
	if (rc)
		goto unregister;
	strscpy(v->name, id ? "Redmi Pad Front HI846" : "Redmi Pad Rear GC08A3", sizeof(v->name));
	video_set_drvdata(v, c);
	v->v4l2_dev = &c->v4l;
	v->fops = &fops;
	v->ioctl_ops = &ioctls;
	v->release = video_device_release_empty;
	v->lock = &c->lock;
	v->queue = q;
	v->device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING | V4L2_CAP_READWRITE;
	rc = video_register_device(v, VFL_TYPE_VIDEO, -1);
	if (!rc)
		return 0;
unregister:
	v4l2_device_unregister(&c->v4l);
fail:
	platform_device_unregister(c->pdev);
	return rc;
}

static int __init camera_init(void)
{
	int i, rc = misc_register(&worker);

	if (rc)
		return rc;
	for (i = 0; i < ARRAY_SIZE(cameras); i++) {
		rc = add_camera(i);
		if (rc) {
			while (i)
				remove_camera(&cameras[--i]);
			misc_deregister(&worker);
			return rc;
		}
	}
	return 0;
}

static void __exit camera_exit(void)
{
	remove_camera(&cameras[1]);
	remove_camera(&cameras[0]);
	misc_deregister(&worker);
}
module_init(camera_init);
module_exit(camera_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Redmi Pad ISP6s V4L2 capture bridge");
