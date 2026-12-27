// SPDX-License-Identifier: GPL-3.0-or-later
// GtkPicture uses GTK_CONTENT_FIT_CONTAIN. Input is already transformed into
// widget coordinates by GTK, including desktop rotation and fractional scaling.
#[derive(Clone, Copy)]
pub(super) struct Preview {
    pub left: f64,
    pub top: f64,
    pub width: f64,
    pub height: f64,
}

use aperture::Mount;

impl Preview {
    pub fn fit(w: f64, h: f64, aspect: f64) -> Option<Self> {
        if !(w > 0. && h > 0. && aspect.is_finite() && aspect > 0.) {
            return None;
        }
        let width = w.min(h * aspect);
        let height = h.min(w / aspect);
        Some(Self {
            left: (w - width) / 2.,
            top: (h - height) / 2.,
            width,
            height,
        })
    }

    pub fn target(&self, x: f64, y: f64, mount: Mount) -> Option<(u16, u16)> {
        let x = (x - self.left) / self.width;
        let y = (y - self.top) / self.height;
        if !(0.0..=1.0).contains(&x) || !(0.0..=1.0).contains(&y) {
            return None;
        }
        let (x, y) = mount.map(x, y);
        Some(((x * 65535.).round() as u16, (y * 65535.).round() as u16))
    }
}

#[cfg(test)]
mod tests {
    use super::{Mount, Preview};
    use Mount::*;

    #[test]
    fn all_mounts() {
        for (t, expected) in [
            (0, (0.75, 0.125)),
            (1, (0.875, 0.75)),
            (2, (0.25, 0.875)),
            (3, (0.125, 0.25)),
        ] {
            let mount = Mount::from_transform(t).unwrap();
            let point = mount.map(0.125, 0.75);
            assert_eq!(point, expected);
            assert_eq!(mount.map(point.0, point.1), (0.125, 0.75));
        }
        assert!(Mount::from_transform(4).is_none());
    }

    #[test]
    fn letterbox_and_mirror() {
        let p = Preview::fit(1200., 600., 4. / 3.).unwrap();
        assert_eq!(p.target(199., 50., Landscape), None);
        assert_eq!(p.target(200., 0., Portrait), Some((0, 0)));
        assert_eq!(p.target(1000., 600., Landscape), Some((0, 65535)));
        assert_eq!(p.target(400., 450., Landscape), Some((49151, 49151)));
        assert_eq!(p.target(600., 300., Portrait), Some((32768, 32768)));
        assert_eq!(p.target(1001., 599., Portrait), None);
    }

    #[test]
    fn portrait() {
        let p = Preview::fit(600., 1200., 4. / 3.).unwrap();
        assert_eq!(p.target(1., 374., Portrait), None);
        assert_eq!(p.target(600., 825., Portrait), Some((65535, 65535)));
        assert_eq!(p.target(1., 826., Landscape), None);
        assert_eq!(p.target(f64::NAN, 600., Portrait), None);
        assert!(Preview::fit(0., 12., 4. / 3.).is_none());
        assert!(Preview::fit(1., 1., 0.).is_none());
    }
}
