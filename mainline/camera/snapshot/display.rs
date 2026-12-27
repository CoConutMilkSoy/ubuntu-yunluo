// SPDX-License-Identifier: GPL-3.0-or-later
use std::cell::{Cell, OnceCell};

use crate::{Camera, Mount, Viewfinder};
use gst::prelude::*;
use gtk::{gio, glib, graphene, gsk, prelude::*, subclass::prelude::*};

const DISPLAY: &str = "org.gnome.Mutter.DisplayConfig";
const PATH: &str = "/org/gnome/Mutter/DisplayConfig";

#[derive(Debug, Default)]
pub(crate) struct Display {
    pub still: OnceCell<gst::Element>,
    pub video: OnceCell<gst::Element>,
    listener: OnceCell<gio::SignalSubscription>,
    mount: Cell<Mount>,
    applied: Cell<Option<Mount>>,
    generation: Cell<u64>,
}

impl Camera {
    pub fn yunluo_sensor(&self) -> Option<&'static str> {
        let name = self.display_name();
        let props = self.properties();
        let card = props
            .get("api.v4l2.cap.card")
            .and_then(|s| s.get::<&str>().ok());
        for (expected, id) in [
            ("Redmi Pad Rear GC08A3", "gc08a3"),
            ("Redmi Pad Front HI846", "hi846"),
        ] {
            if card == Some(expected) || name == expected || name == format!("{expected} (V4L2)") {
                return Some(id);
            }
        }
        None
    }
}

fn panel(reply: &glib::Variant) -> Option<Mount> {
    // Read the logical monitor containing the DSI panel, not the primary
    // monitor or the window's aspect ratio. This also honours manual lock.
    for monitor in reply.try_child_value(2)?.iter() {
        for spec in monitor.try_child_value(5)?.iter() {
            if spec.try_child_value(0)?.str() == Some("DSI-1") {
                return Mount::from_transform(monitor.try_child_value(3)?.get::<u32>()?);
            }
        }
    }
    None
}

impl Display {
    pub fn filter(flip: &OnceCell<gst::Element>) -> gst::Bin {
        let bin = gst::parse::bin_from_description("videoflip name=rotate ! videoconvert", true)
            .expect("Missing GStreamer Good or Base plug-ins");
        flip.set(bin.by_name("rotate").unwrap()).unwrap();
        bin
    }

    // Keep the live YUY2 stream intact. Rotating a child in GTK costs no
    // extra full-frame CPU copy and never renegotiates the sensor format.
    pub fn allocate(&self, child: &gtk::GraphicsOffload, w: i32, h: i32, baseline: i32) {
        let Some(mount) = self.applied.get() else {
            child.allocate(w, h, baseline, None);
            return;
        };
        let (cw, ch) = if mount.swaps_axes() { (h, w) } else { (w, h) };
        let angle = match mount {
            Mount::Portrait => -90.,
            Mount::Landscape => 0.,
            Mount::InvertedPortrait => 90.,
            Mount::InvertedLandscape => 180.,
        };
        let transform = gsk::Transform::new()
            .translate(&graphene::Point::new(w as f32 / 2., h as f32 / 2.))
            .rotate(angle)
            .scale(-1., 1.)
            .translate(&graphene::Point::new(-cw as f32 / 2., -ch as f32 / 2.));
        child.allocate(cw, ch, -1, Some(transform));
    }
}

impl Viewfinder {
    pub fn yunluo_mount(&self) -> Option<Mount> {
        self.imp().display.applied.get()
    }

    pub(crate) fn update_mount(&self) {
        let imp = self.imp();
        let display = &imp.display;

        // Never renegotiate video dimensions in the middle of a recording.
        if imp.is_taking_picture.get() || imp.is_recording_video.borrow().is_some() {
            return;
        }
        let next = self
            .camera()
            .and_then(|c| c.yunluo_sensor())
            .map(|_| display.mount.get());
        if next != display.applied.replace(next) {
            let direction = next.map_or("identity", Mount::direction);
            log::debug!("camera transform: {direction}");
            for flip in [&display.still, &display.video]
                .into_iter()
                .filter_map(OnceCell::get)
            {
                flip.set_property_from_str("video-direction", direction);
            }
            self.queue_allocate();
            self.queue_draw();
        }
    }

    fn read_panel(&self, bus: &gio::DBusConnection) {
        let display = &self.imp().display;
        let current = display.generation.get().wrapping_add(1);
        display.generation.set(current);
        let reply = bus.call_future(
            Some(DISPLAY),
            PATH,
            DISPLAY,
            "GetCurrentState",
            None,
            None,
            gio::DBusCallFlags::NO_AUTO_START,
            1500,
        );
        let weak = self.downgrade();
        glib::spawn_future_local(async move {
            if let Ok(reply) = reply.await
                && let Some(view) = weak.upgrade()
                && let Some(mount) = panel(&reply)
                && view.imp().display.generation.get() == current
            {
                view.imp().display.mount.set(mount);
                view.update_mount();
            }
        });
    }

    pub(crate) fn watch_panel(&self) {
        let weak = self.downgrade();
        glib::spawn_future_local(async move {
            let Ok(bus) = gio::bus_get_future(gio::BusType::Session).await else {
                return;
            };
            let Some(view) = weak.upgrade() else { return };
            let watch = bus.subscribe_to_signal(
                Some(DISPLAY),
                Some(DISPLAY),
                Some("MonitorsChanged"),
                Some(PATH),
                None,
                gio::DBusSignalFlags::NONE,
                move |signal| {
                    if let Some(view) = weak.upgrade() {
                        view.read_panel(signal.connection);
                    }
                },
            );
            let _ = view.imp().display.listener.set(watch);
            view.read_panel(&bus);
        });
    }
}
