/* SPDX-License-Identifier: GPL-2.0-only */
/* LK keeps the L83 DSI host streaming. Both factory modes share the same
 * C-PHY and pixel clocks. Only adjust the vertical front porch. */
#define L83_VFP 0x28

static void yunluo_modes_init(struct simpledrm_device *sdev, struct device *dev)
{
	struct drm_display_mode *fast = &sdev->sysfb.fb_mode, *slow = &sdev->slow;
	struct device_node *touch;
	const char *fw;
	void __iomem *dsi;
	u32 vfp;
	bool panel36, panel44;

	if (!of_machine_is_compatible("xiaomi,yunluo") ||
	    fast->hdisplay != 1200 || fast->vdisplay != 2000)
		return;
	touch = of_find_compatible_node(NULL, NULL, "novatek,nt36523");
	if (!touch)
		return;
	if (of_property_read_string(touch, "firmware-name", &fw)) {
		of_node_put(touch);
		return;
	}
	panel36 = !strcmp(fw, "novatek_nt36523_L83_fw01.bin");
	panel44 = !strcmp(fw, "novatek_nt36523_L83_fw02.bin");
	of_node_put(touch);
	if (!panel36 && !panel44)
		return;

	dsi = devm_ioremap(dev, 0x14013000, 0x1000);
	if (!dsi)
		return;
	vfp = readl(dsi + L83_VFP);
	if (!(readl(dsi) & BIT(0)) || (readl(dsi + 0x14) & 3) != 1 ||
	    readl(dsi + 0x2c) != 2000 ||
	    readl(dsi + 0x20) != (panel36 ? 4 : 2) ||
	    readl(dsi + 0x24) != (panel36 ? 4 : 10) ||
	    (vfp != (panel36 ? 26 : 294) && vfp != (panel36 ? 1042 : 1448))) {
		dev_warn(dev, "Unexpected LK DSI timing, keeping fixed mode (VFP %u)\n", vfp);
		return;
	}
	fast->clock = panel36 ? 240768 : 264405;
	fast->hsync_start = fast->hdisplay + (panel36 ? 60 : 32);
	fast->hsync_end = fast->hsync_start + 10;
	fast->htotal = fast->hsync_end + (panel36 ? 40 : 32);
	fast->vsync_start = fast->vdisplay + (panel36 ? 26 : 294);
	fast->vsync_end = fast->vsync_start + (panel36 ? 4 : 2);
	fast->vtotal = fast->vsync_end + (panel36 ? 4 : 10);
	drm_mode_set_name(fast);
	drm_mode_copy(slow, fast);
	slow->vsync_start = fast->vdisplay + (panel36 ? 1042 : 1448);
	slow->vsync_end = slow->vsync_start + (panel36 ? 4 : 2);
	slow->vtotal = slow->vsync_end + (panel36 ? 4 : 10);
	sdev->dsi = dsi;
	dev_info(dev, "L83 DSI 60/90 Hz enabled, LK VFP %u\n", vfp);
}

static int yunluo_get_modes(struct drm_connector *connector)
{
	struct simpledrm_device *sdev = container_of(connector, struct simpledrm_device,
						    connector);
	struct drm_display_mode *mode;
	int count = drm_sysfb_connector_helper_get_modes(connector);

	mode = drm_mode_duplicate(connector->dev, &sdev->slow);
	if (!mode)
		return count;
	mode->type = DRM_MODE_TYPE_DRIVER;
	drm_mode_probed_add(connector, mode);
	return count + 1;
}

static enum drm_mode_status yunluo_mode_valid(struct drm_crtc *crtc,
					     const struct drm_display_mode *mode)
{
	struct simpledrm_device *sdev = container_of(crtc, struct simpledrm_device, crtc);

	if (drm_mode_equal(mode, &sdev->sysfb.fb_mode) || drm_mode_equal(mode, &sdev->slow))
		return MODE_OK;
	return MODE_BAD;
}

static void yunluo_enable(struct drm_crtc *crtc, struct drm_atomic_commit *state)
{
	struct simpledrm_device *sdev = container_of(crtc, struct simpledrm_device, crtc);
	const struct drm_display_mode *mode = &drm_atomic_get_new_crtc_state(state, crtc)->mode;
	u32 vfp = mode->vsync_start - mode->vdisplay;

	if (yunluo_mode_valid(crtc, mode) != MODE_OK)
		return;
	if (readl(sdev->dsi + L83_VFP) != vfp) {
		writel(vfp, sdev->dsi + L83_VFP);
		if (readl(sdev->dsi + L83_VFP) != vfp)
			drm_err(crtc->dev, "Failed to latch L83 VFP %u\n", vfp);
	}
}

static const struct drm_connector_helper_funcs yunluo_connector_helpers = {
	.get_modes = yunluo_get_modes,
};

static const struct drm_crtc_helper_funcs yunluo_crtc_helpers = {
	.mode_valid = yunluo_mode_valid,
	.atomic_check = drm_sysfb_crtc_helper_atomic_check,
	.atomic_enable = yunluo_enable,
};
