// SPDX-License-Identifier: GPL-2.0-only
/*
 * Xiaomi Redmi Pad L83: native atomic KMS for the MT6789 OVL0_2L path.
 * The C-PHY and video routing are inherited from LK. Stop video on DPMS
 * without toggling the shared NT36523 touch reset or panel bias.
 */
#include <linux/backlight.h>
#include <linux/dma-buf.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/iopoll.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <drm/clients/drm_client_setup.h>
#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_blend.h>
#include <drm/drm_debugfs.h>
#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_fb_dma_helper.h>
#include <drm/drm_fbdev_dma.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem_atomic_helper.h>
#include <drm/drm_gem_dma_helper.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_panel.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_vblank.h>
#include <drm/drm_vblank_helper.h>
#include <video/mipi_display.h>

#define DSI_START	0x00
#define DSI_INTSTA	0x0c
#define DSI_MODE_CTRL	0x14
#define DSI_BUSY	BIT(31)
#define DSI_VFP		0x28
#define DSI_VM_CMD	0x200
#define VM_START	BIT(16)
#define VM_DONE		BIT(5)
#define OVL_INTEN	0x04
#define OVL_INTSTA	0x08
#define OVL_DONE	BIT(1)
#define OVL_CON		0x30
#define OVL_PITCH	0x44
#define OVL_ADDR	0xf40
#define L83_SIZE	((2000 << 16) | 1200)

struct l83_panel {
	struct drm_panel panel;
	void __iomem *dsi;
	struct drm_display_mode modes[2];
	u32 video_mode;
	bool blank;
};

struct yun_display {
	struct drm_device drm;
	struct drm_crtc crtc;
	struct drm_plane plane;
	struct drm_encoder encoder;
	struct drm_connector connector;
	struct l83_panel *l83;
	void __iomem *ovl;
	u32 boot_addr, boot_pitch, boot_con;
	atomic64_t flips, irqs;
};

static struct yun_display *display(struct drm_device *drm)
{
	return container_of(drm, struct yun_display, drm);
}

/* Short DCS packet inserted by MT6789 in the vertical front porch. */
static int l83_dcs(struct l83_panel *l, u8 cmd)
{
	void __iomem *d = l->dsi;
	u32 start = readl(d + DSI_START) & ~VM_START;
	u32 old = readl(d + DSI_VM_CMD), val;
	int ret;

	writel(start, d + DSI_START);
	writel(readl(d + DSI_INTSTA) & ~VM_DONE, d + DSI_INTSTA);
	writel(cmd << 16 | MIPI_DSI_DCS_SHORT_WRITE << 8 | BIT(5) | BIT(0),
	       d + DSI_VM_CMD);
	writel(start | VM_START, d + DSI_START);
	ret = readl_poll_timeout(d + DSI_INTSTA, val, val & VM_DONE, 100, 60000);
	writel(start, d + DSI_START);
	writel(old, d + DSI_VM_CMD);
	if (ret)
		dev_warn_ratelimited(l->panel.dev, "DSI command %#x timeout\n", cmd);
	return ret;
}

/* As in mtk_dsi_start_vdo_mode() and mtk_dsi_trigger() on 5.10. */
static void l83_start_video(struct l83_panel *l)
{
	writel(0, l->dsi + DSI_START);
	writel(l->video_mode, l->dsi + DSI_MODE_CTRL);
	writel(1, l->dsi + DSI_START);
}

/* KTZ8866 probes after early KMS. Look it up only on DPMS changes. */
static void l83_backlight(bool on)
{
	struct backlight_device *bl = backlight_device_get_by_name("yunluo-panel");

	if (!bl)
		return;
	if (on)
		backlight_enable(bl);
	else
		backlight_disable(bl);
	put_device(&bl->dev);
}

static int l83_enable(struct drm_panel *panel)
{
	struct l83_panel *l = container_of(panel, struct l83_panel, panel);

	if (l->blank) {
		l83_start_video(l);
		if (l83_dcs(l, MIPI_DCS_EXIT_SLEEP_MODE)) {
			l83_start_video(l);
			l83_dcs(l, MIPI_DCS_EXIT_SLEEP_MODE);
		}
		msleep(120);
		l83_dcs(l, MIPI_DCS_SET_DISPLAY_ON);
		l->blank = false;
		l83_backlight(true);
	}
	return 0;
}

static int l83_disable(struct drm_panel *panel)
{
	struct l83_panel *l = container_of(panel, struct l83_panel, panel);
	u32 status;

	l83_backlight(false);
	l83_dcs(l, MIPI_DCS_SET_DISPLAY_OFF);
	msleep(20);
	l83_dcs(l, MIPI_DCS_ENTER_SLEEP_MODE);
	msleep(60);
	l->blank = true;

	/* Switch to command mode before dropping START so the current
	 * frame can finish. Keep the PHY programmed for the next enable.
	 */
	writel(0, l->dsi + DSI_MODE_CTRL);
	writel(0, l->dsi + DSI_START);
	if (readl_poll_timeout(l->dsi + DSI_INTSTA, status,
			       !(status & DSI_BUSY), 100, 50000)) {
		dev_warn_ratelimited(panel->dev, "DSI failed to idle, resuming video\n");
		l83_start_video(l);
	}
	return 0;
}

static int l83_modes(struct drm_panel *panel, struct drm_connector *conn)
{
	struct l83_panel *l = container_of(panel, struct l83_panel, panel);
	int i;

	conn->display_info.width_mm = 139;
	conn->display_info.height_mm = 231;
	for (i = 0; i < 2; i++) {
		struct drm_display_mode *m = drm_mode_duplicate(conn->dev, &l->modes[i]);

		if (!m)
			break;
		drm_mode_probed_add(conn, m);
	}
	return i;
}

static const struct drm_panel_funcs panel_funcs = {
	.enable = l83_enable, .disable = l83_disable, .get_modes = l83_modes,
};

static int panel_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct l83_panel *l;
	void __iomem *d;
	bool rev36;
	int i;

	l = devm_drm_panel_alloc(dev, struct l83_panel, panel, &panel_funcs,
				 DRM_MODE_CONNECTOR_DSI);
	if (IS_ERR(l))
		return PTR_ERR(l);
	d = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(d))
		return PTR_ERR(d);
	l->dsi = d;
	l->video_mode = readl(d + DSI_MODE_CTRL);
	rev36 = readl(d + 0x20) == 4 && readl(d + 0x24) == 4;
	if (!(readl(d) & 1) || (readl(d + 0x14) & 3) != 1 ||
	    readl(d + 0x2c) != 2000 ||
	    (!rev36 && (readl(d + 0x20) != 2 || readl(d + 0x24) != 10)))
		return dev_err_probe(dev, -ENODEV, "unsupported L83 DSI timing\n");
	for (i = 0; i < 2; i++) {
		struct drm_display_mode *m = &l->modes[i];

		m->type = DRM_MODE_TYPE_DRIVER | (i ? 0 : DRM_MODE_TYPE_PREFERRED);
		m->clock = rev36 ? 240768 : 264405;
		m->hdisplay = 1200;
		m->hsync_start = 1200 + (rev36 ? 60 : 32);
		m->hsync_end = m->hsync_start + 10;
		m->htotal = m->hsync_end + (rev36 ? 40 : 32);
		m->vdisplay = 2000;
		m->vsync_start = 2000 + (rev36 ? (i ? 1042 : 26) : (i ? 1448 : 294));
		m->vsync_end = m->vsync_start + (rev36 ? 4 : 2);
		m->vtotal = m->vsync_end + (rev36 ? 4 : 10);
		drm_mode_set_name(m);
	}
	return devm_drm_panel_add(dev, &l->panel);
}

static const struct of_device_id panel_ids[] = {
	{ .compatible = "xiaomi,yunluo-l83-panel" }, {}
};
static struct platform_driver panel_driver = {
	.probe = panel_probe,
	.driver = { .name = "panel-l83", .of_match_table = panel_ids, .suppress_bind_attrs = true },
};

static irqreturn_t ovl_irq(int irq, void *data)
{
	struct yun_display *y = data;
	u32 status = readl(y->ovl + OVL_INTSTA);

	if (!(status & OVL_DONE))
		return IRQ_NONE;
	writel(~(u32)OVL_DONE, y->ovl + OVL_INTSTA);
	atomic64_inc(&y->irqs);
	drm_crtc_handle_vblank(&y->crtc);
	return IRQ_HANDLED;
}

static int vblank_on(struct drm_crtc *crtc)
{
	struct yun_display *y = display(crtc->dev);

	writel(0, y->ovl + OVL_INTSTA);
	writel(OVL_DONE, y->ovl + OVL_INTEN);
	return 0;
}

static void vblank_off(struct drm_crtc *crtc)
{
	writel(0, display(crtc->dev)->ovl + OVL_INTEN);
}

static int check_plane(struct drm_plane *plane, struct drm_atomic_commit *commit)
{
	struct drm_plane_state *p = drm_atomic_get_new_plane_state(commit, plane);
	struct drm_crtc_state *c;
	dma_addr_t addr;

	if (!p->crtc || !p->fb)
		return 0;
	c = drm_atomic_get_crtc_state(commit, p->crtc);
	if (IS_ERR(c))
		return PTR_ERR(c);
	if (p->fb->pitches[0] > U16_MAX || p->fb->pitches[0] % 16 ||
	    p->src_x || p->src_y || p->fb->width != 1200 || p->fb->height != 2000)
		return -EINVAL;
	addr = drm_fb_dma_get_gem_obj(p->fb, 0)->dma_addr + p->fb->offsets[0];
	if (!IS_ALIGNED(addr, 16) || addr + 1999ULL * p->fb->pitches[0] + 4800 > BIT_ULL(32))
		return -ERANGE;
	return drm_atomic_helper_check_plane_state(p, c, DRM_PLANE_NO_SCALING,
						  DRM_PLANE_NO_SCALING, false, true);
}

static void update_plane(struct drm_plane *plane, struct drm_atomic_commit *commit)
{
	struct yun_display *y = display(plane->dev);
	struct drm_plane_state *p = drm_atomic_get_new_plane_state(commit, plane);
	dma_addr_t addr;

	if (!p->fb || !p->visible || !p->crtc->state->active)
		return;
	addr = drm_fb_dma_get_gem_addr(p->fb, p, 0);
	/* One opaque primary plane. The X byte in a GBM buffer is undefined. */
	writel((y->boot_con & ~BIT(8)) | 0xff, y->ovl + OVL_CON);
	writel((y->boot_pitch & 0xffff0000) | p->fb->pitches[0], y->ovl + OVL_PITCH);
	writel(lower_32_bits(addr), y->ovl + OVL_ADDR);
	atomic64_inc(&y->flips);
}

static const struct drm_plane_helper_funcs plane_helpers = {
	.prepare_fb = drm_gem_plane_helper_prepare_fb,
	.atomic_check = check_plane,
	.atomic_update = update_plane,
};
static const struct drm_plane_funcs plane_funcs = {
	.update_plane = drm_atomic_helper_update_plane,
	.disable_plane = drm_atomic_helper_disable_plane,
	.destroy = drm_plane_cleanup,
	.atomic_create_state = drm_atomic_helper_plane_create_state,
	.atomic_duplicate_state = drm_atomic_helper_plane_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_plane_destroy_state,
};

static enum drm_mode_status valid_mode(struct drm_crtc *crtc, const struct drm_display_mode *mode)
{
	struct l83_panel *l = display(crtc->dev)->l83;

	return drm_mode_equal(mode, &l->modes[0]) || drm_mode_equal(mode, &l->modes[1]) ?
		MODE_OK : MODE_BAD;
}

static int check_crtc(struct drm_crtc *crtc, struct drm_atomic_commit *commit)
{
	struct drm_crtc_state *s = drm_atomic_get_new_crtc_state(commit, crtc);

	return s->enable ? drm_atomic_helper_check_crtc_primary_plane(s) : 0;
}

static void enable_crtc(struct drm_crtc *crtc, struct drm_atomic_commit *commit)
{
	struct yun_display *y = display(crtc->dev);
	struct drm_display_mode *mode = &crtc->state->mode;

	drm_panel_prepare(&y->l83->panel);
	writel(mode->vsync_start - mode->vdisplay, y->l83->dsi + DSI_VFP);
	drm_crtc_vblank_on(crtc);
	drm_panel_enable(&y->l83->panel);
}

static void disable_crtc(struct drm_crtc *crtc, struct drm_atomic_commit *commit)
{
	struct yun_display *y = display(crtc->dev);

	drm_crtc_vblank_off(crtc);
	drm_panel_disable(&y->l83->panel);
	writel(y->boot_addr, y->ovl + OVL_ADDR);
	writel(y->boot_pitch, y->ovl + OVL_PITCH);
	writel(y->boot_con, y->ovl + OVL_CON);
	msleep(20);
	drm_panel_unprepare(&y->l83->panel);
}

static const struct drm_crtc_helper_funcs crtc_helpers = {
	.atomic_check = check_crtc,
	.mode_valid = valid_mode,
	.atomic_enable = enable_crtc,
	.atomic_disable = disable_crtc,
	.atomic_flush = drm_crtc_vblank_atomic_flush,
};
static const struct drm_crtc_funcs crtc_funcs = {
	.atomic_create_state = drm_atomic_helper_crtc_create_state,
	.destroy = drm_crtc_cleanup,
	.set_config = drm_atomic_helper_set_config,
	.page_flip = drm_atomic_helper_page_flip,
	.atomic_duplicate_state = drm_atomic_helper_crtc_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_crtc_destroy_state,
	.enable_vblank = vblank_on, .disable_vblank = vblank_off,
};

static int get_modes(struct drm_connector *conn)
{
	return drm_panel_get_modes(&display(conn->dev)->l83->panel, conn);
}

static const struct drm_connector_helper_funcs connector_helpers = { .get_modes = get_modes };
static const struct drm_connector_funcs connector_funcs = {
	.fill_modes = drm_helper_probe_single_connector_modes,
	.destroy = drm_connector_cleanup,
	.atomic_create_state = drm_atomic_helper_connector_create_state,
	.atomic_duplicate_state = drm_atomic_helper_connector_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_connector_destroy_state,
};
static const struct drm_encoder_funcs encoder_funcs = { .destroy = drm_encoder_cleanup };
static const struct drm_mode_config_funcs modeset = {
	.fb_create = drm_gem_fb_create,
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};

static int scanout_show(struct seq_file *m, void *unused)
{
	struct drm_info_node *node = m->private;
	struct yun_display *y = display(node->minor->dev);
	struct drm_plane_state *s;
	int ret = drm_modeset_lock_single_interruptible(&y->plane.mutex);

	if (ret)
		return ret;
	s = y->plane.state;
	if (s && s->fb && s->visible) {
		struct drm_gem_object *obj = drm_gem_fb_get_obj(s->fb, 0);
		dma_addr_t a = drm_fb_dma_get_gem_addr(s->fb, s, 0);
		u64 inode = 0;

		mutex_lock(&y->drm.object_name_lock);
		if (obj->dma_buf)
			inode = file_inode(obj->dma_buf->file)->i_ino;
		mutex_unlock(&y->drm.object_name_lock);
		seq_printf(m, "fb=%u pitch=%u hw_pitch=%u addr_match=%u imported=%u inode=%llu\n",
			   s->fb->base.id, s->fb->pitches[0], readl(y->ovl + OVL_PITCH) & 0xffff,
			   a == readl(y->ovl + OVL_ADDR), !!obj->import_attach, inode);
	}
	seq_printf(m, "streaming=%u busy=%u line=%u\n",
		   readl(y->l83->dsi + DSI_START) & 1,
		   !!(readl(y->l83->dsi + DSI_INTSTA) & DSI_BUSY),
		   (readl(y->ovl + 0x244) >> 16) & 0x1fff);
	seq_printf(m, "flips=%lld vblanks=%lld vfp=%u\n", atomic64_read(&y->flips),
		   atomic64_read(&y->irqs), readl(y->l83->dsi + DSI_VFP));
	drm_modeset_unlock(&y->plane.mutex);
	return 0;
}

static const struct drm_info_list stats[] = { { "yunluo_scanout", scanout_show } };
static void debug_init(struct drm_minor *minor)
{
	drm_debugfs_create_files(stats, ARRAY_SIZE(stats), minor->debugfs_root, minor);
}

DEFINE_DRM_GEM_DMA_FOPS(yun_fops);
static const struct drm_driver yun_drm = {
	.driver_features = DRIVER_MODESET | DRIVER_GEM | DRIVER_ATOMIC,
	.name = "mediatek", .desc = "MT6789 L83 display", .major = 1, .minor = 0,
	.fops = &yun_fops,
	DRM_GEM_DMA_DRIVER_OPS,
	DRM_FBDEV_DMA_DRIVER_OPS,
	.debugfs_init = debug_init,
};

static int display_probe(struct platform_device *pdev)
{
	static const u32 formats[] = { DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888 };
	static const u64 modifiers[] = { DRM_FORMAT_MOD_LINEAR, DRM_FORMAT_MOD_INVALID };
	struct device *dev = &pdev->dev;
	struct device_node *node;
	struct drm_panel *panel;
	struct yun_display *y;
	struct drm_device *drm;
	int irq, ret;

	node = of_parse_phandle(dev->of_node, "panel", 0);
	if (!node)
		return -EINVAL;
	panel = of_drm_find_panel(node);
	of_node_put(node);
	if (IS_ERR(panel))
		return PTR_ERR(panel);
	y = devm_drm_dev_alloc(dev, &yun_drm, struct yun_display, drm);
	if (IS_ERR(y))
		return PTR_ERR(y);
	drm = &y->drm;
	y->l83 = container_of(panel, struct l83_panel, panel);
	y->ovl = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(y->ovl))
		return PTR_ERR(y->ovl);
	y->boot_addr = readl(y->ovl + OVL_ADDR);
	y->boot_pitch = readl(y->ovl + OVL_PITCH);
	y->boot_con = readl(y->ovl + OVL_CON);
	if (readl(y->ovl + 0x38) != L83_SIZE || readl(y->ovl + 0x2c) != 1 ||
	    (y->boot_con & 0xf000) != 0x2000 || (y->boot_pitch & 0xffff) != 4864 ||
	    readl(y->ovl + 0xf4c) & 0xf)
		return dev_err_probe(dev, -ENODEV, "unsupported OVL handoff\n");
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	ret = drmm_mode_config_init(drm);
	if (ret)
		return ret;
	drm->mode_config.funcs = &modeset;
	drm->mode_config.min_width = drm->mode_config.max_width = 1200;
	drm->mode_config.min_height = drm->mode_config.max_height = 2000;
	drm->mode_config.preferred_depth = 24;
	ret = drm_universal_plane_init(drm, &y->plane, 1, &plane_funcs,
				       formats, ARRAY_SIZE(formats), modifiers,
				       DRM_PLANE_TYPE_PRIMARY, NULL);
	if (ret)
		return ret;
	drm_plane_helper_add(&y->plane, &plane_helpers);
	ret = drm_plane_create_blend_mode_property(&y->plane, BIT(DRM_MODE_BLEND_PIXEL_NONE));
	if (ret)
		return ret;
	ret = drm_crtc_init_with_planes(drm, &y->crtc, &y->plane, NULL, &crtc_funcs, NULL);
	if (ret)
		return ret;
	drm_crtc_helper_add(&y->crtc, &crtc_helpers);
	ret = drm_encoder_init(drm, &y->encoder, &encoder_funcs, DRM_MODE_ENCODER_DSI, NULL);
	if (ret)
		return ret;
	y->encoder.possible_crtcs = drm_crtc_mask(&y->crtc);
	ret = drm_connector_init(drm, &y->connector, &connector_funcs, DRM_MODE_CONNECTOR_DSI);
	if (ret)
		return ret;
	drm_connector_helper_add(&y->connector, &connector_helpers);
	ret = drm_connector_attach_encoder(&y->connector, &y->encoder);
	if (ret)
		return ret;
	ret = drm_vblank_init(drm, 1);
	if (ret)
		return ret;
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	vblank_off(&y->crtc);
	ret = devm_request_irq(dev, irq, ovl_irq, 0, "yunluo-ovl", y);
	if (ret)
		return ret;
	drm_mode_config_reset(drm);
	platform_set_drvdata(pdev, y);
	ret = drm_dev_register(drm, 0);
	if (ret)
		return ret;
	drm_client_setup_with_fourcc(drm, DRM_FORMAT_XRGB8888);
	return 0;
}

static void display_shutdown(struct platform_device *pdev)
{
	struct yun_display *y = platform_get_drvdata(pdev);

	if (y)
		drm_atomic_helper_shutdown(&y->drm);
}

static const struct of_device_id display_ids[] = {
	{ .compatible = "mediatek,mt6789-yunluo-display" }, {}
};
static struct platform_driver display_driver = {
	.probe = display_probe,
	.shutdown = display_shutdown,
	.driver = { .name = "mt6789-display", .of_match_table = display_ids, .suppress_bind_attrs = true },
};
static int __init yun_display_init(void)
{
	struct platform_driver *drivers[] = { &panel_driver, &display_driver };

	return platform_register_drivers(drivers, ARRAY_SIZE(drivers));
}
device_initcall(yun_display_init);
MODULE_LICENSE("GPL");
