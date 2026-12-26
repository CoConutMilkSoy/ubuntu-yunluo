/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef REDMI_CAMERA_H
#define REDMI_CAMERA_H

#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/dma-mapping.h>
#include <linux/platform_device.h>
#include <media/media-device.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/videobuf2-v4l2.h>

#include "redmi-isp.h"

#define REDMI_WIDTH 1632
#define REDMI_HEIGHT 1224
#define REDMI_RAW_SIZE (REDMI_WIDTH * REDMI_HEIGHT)
#define REDMI_BYTES (2 * REDMI_RAW_SIZE)

enum redmi_path { REAR, FRONT, STATS, PARAMS, NUM_PATHS };
enum redmi_block { GC08A3, HI846, LENS, SENINF, CAMSV, DIP, NUM_ENTITIES };

struct cam_reg {
	u16 reg;
	u32 val;
};

struct redmi_camera;
struct sensors;
struct redmi_hw;

struct redmi_node {
	struct redmi_camera *cam;
	enum redmi_path path;
	struct video_device vdev;
	struct media_pad pad;
	struct vb2_queue queue;
	struct mutex lock;
	struct list_head buffers;
	struct v4l2_ctrl_handler ctrls;
	struct v4l2_ctrl *ae, *exposure, *analogue, *digital;
	struct v4l2_ctrl *awb, *red, *blue, *af, *focus;
	struct redmi_isp_settings actual;
};

struct redmi_entity {
	struct v4l2_subdev sd;
	struct v4l2_ctrl_handler ctrls;
	struct media_pad pads[6];
	struct redmi_camera *cam;
	enum redmi_block type;
};

struct redmi_camera {
	struct device *dev;
	struct sensors *sensors;
	struct device *camsv, *dip;
	struct redmi_hw *hw;
	struct media_device media;
	struct media_pipeline pipe;
	struct v4l2_device v4l2;
	struct redmi_entity entity[NUM_ENTITIES];
	struct redmi_node nodes[NUM_PATHS];

	/* route serialises STREAMON/OFF of the two mutually exclusive sources.
	 * buffers protects VB2 lists and the parameters mailbox. The capture
	 * thread never takes a VB2 queue mutex or route.
	 */
	struct mutex route;
	struct mutex buffers;
	struct task_struct *thread;
	struct redmi_node *active;
	u32 stream, sequence;
	bool pending, applied, ready;
	struct redmi_isp_params next, params;
	struct redmi_isp_stats stats;
	struct redmi_isp_settings programmed;
	u32 digital_delay[2];
};

int redmi_register_video(struct redmi_camera *cam);
void redmi_unregister_video(struct redmi_camera *cam);

int redmi_sensor_probe(struct redmi_camera *cam);
struct device *redmi_sensor_dev(struct sensors *s, enum redmi_block type);
int redmi_sensor_prepare(struct sensors *s, unsigned int slot);
int redmi_sensor_stream(struct sensors *s, bool on);
void redmi_sensor_off(struct sensors *s);
int redmi_sensor_check(struct sensors *s);
void redmi_calibrate(struct sensors *s, struct redmi_isp_calibration *cal);
int redmi_sensor_adjust(struct sensors *s, const struct redmi_isp_settings *old,
			const struct redmi_isp_settings *settings);

int redmi_hw_probe(struct platform_device *pdev, bool dip);
int redmi_hw_bind(struct redmi_camera *cam);
void redmi_hw_unbind(struct redmi_camera *cam);
int redmi_hw_start(struct redmi_camera *cam);
void redmi_hw_stop(struct redmi_camera *cam);
int redmi_hw_wait(struct redmi_camera *cam, u32 sequence);
int redmi_hw_process(struct redmi_camera *cam, dma_addr_t dst, u32 digital);
void redmi_hw_meter(struct redmi_camera *cam, struct redmi_isp_stats *stats);
bool redmi_hw_quarantined(struct redmi_camera *cam);
bool redmi_valid_params(const struct redmi_isp_params *p);
void redmi_defaults(struct redmi_camera *cam);

static inline bool redmi_dma_valid(dma_addr_t addr, size_t size)
{
	return upper_32_bits(addr) == 2 && lower_32_bits(addr) &&
	       IS_ALIGNED(addr, 16) && upper_32_bits(addr + size - 1) == 2;
}
#endif
