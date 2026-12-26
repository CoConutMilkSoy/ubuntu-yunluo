// SPDX-License-Identifier: GPL-2.0-only
/* Logical routes share one CAMSV4 and one memory-fed ISP6s DIP. */
#include <linux/component.h>
#include <linux/module.h>
#include <linux/of.h>

#include "redmi-camera.h"

#define REAR10 MEDIA_BUS_FMT_SGRBG10_1X10
#define FRONT10 MEDIA_BUS_FMT_SRGGB10_1X10
#define REAR8 MEDIA_BUS_FMT_SGRBG8_1X8
#define FRONT8 MEDIA_BUS_FMT_SRGGB8_1X8
#define META MEDIA_BUS_FMT_METADATA_FIXED
#define YUYV MEDIA_BUS_FMT_YUYV8_1X16
#define LINK (MEDIA_LNK_FL_ENABLED | MEDIA_LNK_FL_IMMUTABLE)

struct block_info {
	const char *name;
	u32 function;
	unsigned int sinks, pads;
	u32 code[6];
};

static const struct block_info blocks[] = {
	[GC08A3] = { "gc08a3 rear", MEDIA_ENT_F_CAM_SENSOR, 0, 1, { REAR10 } },
	[HI846] = { "hi846 front", MEDIA_ENT_F_CAM_SENSOR, 0, 1, { FRONT10 } },
	[LENS] = { "cn3927af", MEDIA_ENT_F_LENS, 0, 0 },
	[SENINF] = { "mt6789-seninf", MEDIA_ENT_F_VID_MUX, 2, 4,
		     { REAR10, FRONT10, REAR10, FRONT10 } },
	[CAMSV] = { "mt6789-camsv4", MEDIA_ENT_F_PROC_VIDEO_PIXEL_FORMATTER, 2, 4,
		    { REAR10, FRONT10, REAR8, FRONT8 } },
	[DIP] = { "mt6789-isp6s", MEDIA_ENT_F_PROC_VIDEO_ISP, 3, 6,
		  { REAR8, FRONT8, META, YUYV, YUYV, META } },
};

/* Both TRY and ACTIVE always negotiate the single wired mode. */
static int fixed_format(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			struct v4l2_subdev_format *fmt)
{
	struct redmi_entity *e = container_of(sd, struct redmi_entity, sd);
	u32 code = blocks[e->type].code[fmt->pad];

	fmt->format = (struct v4l2_mbus_framefmt) {
		.code = code, .field = V4L2_FIELD_NONE,
		.colorspace = code == YUYV ? V4L2_COLORSPACE_SMPTE170M : V4L2_COLORSPACE_RAW,
	};
	if (code != META) {
		fmt->format.width = REDMI_WIDTH;
		fmt->format.height = REDMI_HEIGHT;
	}
	return 0;
}

static int set_format(struct v4l2_subdev *sd, const struct v4l2_subdev_client_info *client,
		      struct v4l2_subdev_state *state, struct v4l2_subdev_format *fmt)
{
	return fixed_format(sd, state, fmt);
}

static int enum_code(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
		     struct v4l2_subdev_mbus_code_enum *code)
{
	struct redmi_entity *e = container_of(sd, struct redmi_entity, sd);

	if (code->index)
		return -EINVAL;
	code->code = blocks[e->type].code[code->pad];
	return 0;
}

static int enum_size(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
		     struct v4l2_subdev_frame_size_enum *size)
{
	struct redmi_entity *e = container_of(sd, struct redmi_entity, sd);

	if (blocks[e->type].code[size->pad] == META)
		return -ENOTTY;
	if (size->index || size->code != blocks[e->type].code[size->pad])
		return -EINVAL;
	size->min_width = size->max_width = REDMI_WIDTH;
	size->min_height = size->max_height = REDMI_HEIGHT;
	return 0;
}

static int sensor_enable(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			 u32 pad, u64 mask)
{
	struct redmi_entity *e = container_of(sd, struct redmi_entity, sd);

	return redmi_sensor_stream(e->cam->sensors, true);
}

static int sensor_disable(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			  u32 pad, u64 mask)
{
	struct redmi_entity *e = container_of(sd, struct redmi_entity, sd);

	return redmi_sensor_stream(e->cam->sensors, false);
}

static int sensor_crop(struct v4l2_subdev *sd, const struct v4l2_subdev_client_info *client,
		       struct v4l2_subdev_state *state, struct v4l2_subdev_selection *sel)
{
	struct redmi_entity *e = container_of(sd, struct redmi_entity, sd);
	unsigned int border = e->type == HI846 ? 8 : 0;

	switch (sel->target) {
	case V4L2_SEL_TGT_NATIVE_SIZE:
		sel->r = (struct v4l2_rect){ 0, 0, 3264 + 2 * border, 2448 + 2 * border };
		break;
	case V4L2_SEL_TGT_CROP_BOUNDS:
	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP:
		sel->r = (struct v4l2_rect){ border, border, 3264, 2448 };
		break;
	default:
		return -EINVAL;
	}
	return 0;
}

static int set_crop(struct v4l2_subdev *sd, const struct v4l2_subdev_client_info *client,
		    struct v4l2_subdev_state *state, struct v4l2_subdev_selection *sel)
{
	if (sel->target != V4L2_SEL_TGT_CROP)
		return -EINVAL;
	return sensor_crop(sd, client, state, sel);
}

static const struct v4l2_subdev_pad_ops sensor_pads = {
	.enum_mbus_code = enum_code, .enum_frame_size = enum_size,
	.get_fmt = fixed_format, .set_fmt = set_format,
	.get_selection = sensor_crop, .set_selection = set_crop,
	.enable_streams = sensor_enable, .disable_streams = sensor_disable,
};

static const struct v4l2_subdev_pad_ops isp_pads = {
	.enum_mbus_code = enum_code, .enum_frame_size = enum_size,
	.get_fmt = fixed_format, .set_fmt = set_format,
};

static const struct v4l2_subdev_ops sensor_ops = { .pad = &sensor_pads };
static const struct v4l2_subdev_ops isp_ops = { .pad = &isp_pads };
static const struct v4l2_subdev_ops lens_ops;

static int validate_link(struct media_link *link)
{
	if (is_media_entity_v4l2_video_device(link->source->entity))
		return link->sink->index == 2 ? 0 : -EINVAL;
	return v4l2_subdev_link_validate(link);
}

static const struct media_entity_operations entity_ops = {
	.link_validate = validate_link,
};

static void remove_entities(struct redmi_camera *cam)
{
	int i;

	for (i = NUM_ENTITIES - 1; i >= 0; i--) {
		struct v4l2_subdev *sd = &cam->entity[i].sd;

		if (!sd->v4l2_dev)
			continue;
		v4l2_device_unregister_subdev(sd);
		v4l2_subdev_cleanup(sd);
		media_entity_cleanup(&sd->entity);
		v4l2_ctrl_handler_free(&cam->entity[i].ctrls);
	}
}

static bool lens_control(const struct v4l2_ctrl *ctrl)
{
	return ctrl->id == V4L2_CID_FOCUS_AUTO || ctrl->id == V4L2_CID_FOCUS_ABSOLUTE;
}

static bool sensor_control(const struct v4l2_ctrl *ctrl)
{
	return !lens_control(ctrl);
}

static void read_only(struct v4l2_ctrl_handler *h, u32 id, unsigned int value)
{
	struct v4l2_ctrl *c = v4l2_ctrl_new_std(h, NULL, id, value, value, 1, value);

	if (c)
		c->flags |= V4L2_CTRL_FLAG_READ_ONLY;
}

static int subdev_controls(struct redmi_entity *e)
{
	bool front = e->type == HI846;
	struct v4l2_ctrl_handler *h = &e->ctrls;
	struct redmi_node *node = &e->cam->nodes[front ? FRONT : REAR];

	v4l2_ctrl_handler_init(h, 16);
	e->sd.ctrl_handler = h;
	v4l2_ctrl_add_handler(h, &node->ctrls, e->type == LENS ? lens_control : sensor_control,
			      true);
	if (e->type != LENS) {
		/* Analogue crop is 3264 x 2448 before the 2x2 binning step. */
		read_only(h, V4L2_CID_PIXEL_RATE, front ? 288000000 : 280000000);
		read_only(h, V4L2_CID_HBLANK, (front ? 3800 : 3640) - 3264);
		read_only(h, V4L2_CID_VBLANK, (front ? 2526 : 2548) - 2448);
		read_only(h, V4L2_CID_HFLIP, 1);
		read_only(h, V4L2_CID_VFLIP, front);
	}
	return h->error;
}

static int add_entity(struct redmi_camera *cam, enum redmi_block type)
{
	struct redmi_entity *e = &cam->entity[type];
	struct v4l2_subdev *sd = &e->sd;
	const struct block_info *b = &blocks[type];
	unsigned int i;
	int ret;

	e->cam = cam;
	e->type = type;
	v4l2_subdev_init(sd, type == LENS ? &lens_ops : type < LENS ? &sensor_ops : &isp_ops);
	strscpy(sd->name, b->name);
	sd->flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	sd->entity.function = b->function;
	sd->entity.ops = &entity_ops;
	if (type <= LENS) {
		sd->dev = redmi_sensor_dev(cam->sensors, type);
		ret = subdev_controls(e);
		if (ret)
			goto controls;
	} else {
		sd->dev = type == DIP ? cam->dip : cam->camsv;
	}
	for (i = 0; i < b->pads; i++)
		e->pads[i].flags = i < b->sinks ? MEDIA_PAD_FL_SINK : MEDIA_PAD_FL_SOURCE;
	ret = media_entity_pads_init(&sd->entity, b->pads, e->pads);
	if (ret)
		goto controls;
	ret = v4l2_subdev_init_finalize(sd);
	if (ret)
		goto cleanup;
	ret = v4l2_device_register_subdev(&cam->v4l2, sd);
	if (!ret)
		return 0;
	v4l2_subdev_cleanup(sd);
cleanup:
	media_entity_cleanup(&sd->entity);
controls:
	v4l2_ctrl_handler_free(&e->ctrls);
	return ret;
}

static int connect_graph(struct redmi_camera *cam)
{
	struct media_entity *seninf = &cam->entity[SENINF].sd.entity;
	struct media_entity *sv = &cam->entity[CAMSV].sd.entity;
	struct media_entity *dip = &cam->entity[DIP].sd.entity;
	struct media_link *lens;
	int i, ret;

	lens = media_create_ancillary_link(&cam->entity[GC08A3].sd.entity,
					   &cam->entity[LENS].sd.entity);
	if (IS_ERR(lens))
		return PTR_ERR(lens);
	for (i = 0; i < 2; i++) {
		ret = media_create_pad_link(&cam->entity[i].sd.entity, 0, seninf, i, LINK);
		if (ret)
			return ret;
		ret = media_create_pad_link(seninf, 2 + i, sv, i, LINK);
		if (ret)
			return ret;
		ret = media_create_pad_link(sv, 2 + i, dip, i, LINK);
		if (ret)
			return ret;
		ret = media_create_pad_link(dip, 3 + i, &cam->nodes[i].vdev.entity, 0, LINK);
		if (ret)
			return ret;
	}
	ret = media_create_pad_link(dip, 5, &cam->nodes[STATS].vdev.entity, 0, LINK);
	if (ret)
		return ret;
	return media_create_pad_link(&cam->nodes[PARAMS].vdev.entity, 0, dip, 2, LINK);
}

static int master_bind(struct device *dev)
{
	struct redmi_camera *cam = dev_get_drvdata(dev);
	int ret, i;

	ret = component_bind_all(dev, cam);
	if (ret)
		return ret;
	ret = redmi_hw_bind(cam);
	if (ret)
		goto unbind;
	cam->media.dev = dev;
	strscpy(cam->media.model, "Redmi Pad ISP6s");
	snprintf(cam->media.bus_info, sizeof(cam->media.bus_info), "platform:%s", dev_name(dev));
	media_device_init(&cam->media);
	cam->v4l2.mdev = &cam->media;
	ret = v4l2_device_register(dev, &cam->v4l2);
	if (ret)
		goto cleanup;
	ret = redmi_register_video(cam);
	if (ret)
		goto unregister;
	for (i = 0; i < NUM_ENTITIES; i++) {
		ret = add_entity(cam, i);
		if (ret)
			goto entities;
	}
	ret = connect_graph(cam);
	if (ret)
		goto entities;
	ret = v4l2_device_register_subdev_nodes(&cam->v4l2);
	if (ret)
		goto entities;
	ret = media_device_register(&cam->media);
	if (ret)
		goto entities;
	scoped_guard(mutex, &cam->route)
		cam->ready = true;
	dev_info(dev, "GC08A3 and HI846 via SENINF, CAMSV4 and ISP6s ready\n");
	return 0;

entities:
	remove_entities(cam);
	redmi_unregister_video(cam);
unregister:
	v4l2_device_unregister(&cam->v4l2);
cleanup:
	media_device_cleanup(&cam->media);
	redmi_hw_unbind(cam);
unbind:
	component_unbind_all(dev, cam);
	return ret;
}

static void master_unbind(struct device *dev)
{
	struct redmi_camera *cam = dev_get_drvdata(dev);

	scoped_guard(mutex, &cam->route)
		cam->ready = false;
	media_device_unregister(&cam->media);
	remove_entities(cam);
	redmi_unregister_video(cam);
	v4l2_device_unregister(&cam->v4l2);
	media_device_cleanup(&cam->media);
	redmi_hw_unbind(cam);
	component_unbind_all(dev, cam);
}

static const struct component_master_ops master_ops = {
	.bind = master_bind, .unbind = master_unbind,
};

static int component_bind(struct device *dev, struct device *master, void *data)
{
	struct redmi_camera *cam = data;

	if (of_device_is_compatible(dev->of_node, "xiaomi,yunluo-dip"))
		cam->dip = dev;
	else
		cam->camsv = dev;
	return 0;
}

static const struct component_ops engine_ops = {
	.bind = component_bind,
};

static int match_engine(struct device *dev, void *data)
{
	return of_device_is_compatible(dev->of_node, data);
}

static void free_camera(void *cam)
{
	kvfree(cam);
}

static int redmi_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct component_match *match = NULL;
	struct redmi_camera *cam;
	int ret;

	if (!of_device_is_compatible(dev->of_node, "xiaomi,yunluo-camera-sensors")) {
		ret = redmi_hw_probe(pdev, of_device_is_compatible(dev->of_node,
								  "xiaomi,yunluo-dip"));
		if (ret)
			return ret;
		return component_add(dev, &engine_ops);
	}

	cam = kvzalloc_obj(*cam);
	if (!cam)
		return -ENOMEM;
	ret = devm_add_action_or_reset(dev, free_camera, cam);
	if (ret)
		return ret;
	cam->dev = dev;
	mutex_init(&cam->route);
	mutex_init(&cam->buffers);
	platform_set_drvdata(pdev, cam);
	ret = redmi_sensor_probe(cam);
	if (ret)
		return dev_err_probe(dev, ret, "cannot bind sensor supplies or I2C buses\n");
	component_match_add(dev, &match, match_engine, "xiaomi,yunluo-camsv4");
	component_match_add(dev, &match, match_engine, "xiaomi,yunluo-dip");
	return component_master_add_with_match(dev, &master_ops, match);
}

static void redmi_remove(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;

	if (of_device_is_compatible(dev->of_node, "xiaomi,yunluo-camera-sensors"))
		component_master_del(dev, &master_ops);
	else
		component_del(dev, &engine_ops);
}

static const struct of_device_id redmi_ids[] = {
	{ .compatible = "xiaomi,yunluo-camera-sensors" },
	{ .compatible = "xiaomi,yunluo-camsv4" },
	{ .compatible = "xiaomi,yunluo-dip" },
	{}
};
MODULE_DEVICE_TABLE(of, redmi_ids);

static struct platform_driver redmi_driver = {
	.driver = {
		.name = "mt6789-isp6s",
		.of_match_table = redmi_ids,
		.suppress_bind_attrs = true,
	},
	.probe = redmi_probe,
	.remove = redmi_remove,
};
module_platform_driver(redmi_driver);

MODULE_IMPORT_NS("DMA_BUF");
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Redmi Pad MT6789 SENINF, CAMSV4 and ISP6s V4L2 pipeline");
