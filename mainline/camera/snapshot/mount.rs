// SPDX-License-Identifier: GPL-3.0-or-later
// Both V4L2 sources need the same reflection as Snapshot's original preview
// in the tablet's reference landscape (Mutter transform 1, left edge up).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Mount {
    Portrait,
    #[default]
    Landscape,
    InvertedPortrait,
    InvertedLandscape,
}

impl Mount {
    pub fn from_transform(t: u32) -> Option<Self> {
        Some(match t {
            0 => Self::Portrait,
            1 => Self::Landscape,
            2 => Self::InvertedPortrait,
            3 => Self::InvertedLandscape,
            _ => return None,
        })
    }

    pub fn swaps_axes(self) -> bool {
        matches!(self, Self::Portrait | Self::InvertedPortrait)
    }

    pub fn direction(self) -> &'static str {
        match self {
            Self::Portrait => "ul-lr",
            Self::Landscape => "horiz",
            Self::InvertedPortrait => "ur-ll",
            Self::InvertedLandscape => "vert",
        }
    }

    // Each of the four reflections is its own inverse. Used for both
    // preview-to-RAW tap coordinates and RAW-to-preview marker placement.
    pub fn map(self, x: f64, y: f64) -> (f64, f64) {
        match self {
            Self::Portrait => (y, x),
            Self::Landscape => (1. - x, y),
            Self::InvertedPortrait => (1. - y, 1. - x),
            Self::InvertedLandscape => (x, 1. - y),
        }
    }
}
