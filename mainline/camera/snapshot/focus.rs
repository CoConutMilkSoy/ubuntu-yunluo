// SPDX-License-Identifier: GPL-3.0-or-later
// Redmi Pad L83. The application only selects a metering region. The local
// redmiaiq controller owns calibration, lens limits, settling and AF tracking.
mod geometry;

use std::cell::Cell;
use std::path::Path;
use std::rc::Rc;
use std::time::{Duration, Instant};

use adw::prelude::*;
use gtk::{gio, glib};
use serde_json::{Value, json};

use geometry::Preview;

#[derive(Clone, Copy, PartialEq)]
enum State {
    Searching,
    Locked,
    Failed,
}

#[derive(Clone, Copy)]
struct Mark {
    x: u16,
    y: u16,
    state: State,
}

#[derive(Default)]
struct Indicator {
    serial: Cell<u64>,
    mark: Cell<Option<Mark>>,
}

impl Indicator {
    fn clear(&self, area: &gtk::DrawingArea) {
        self.serial.set(self.serial.get().wrapping_add(1));
        if self.mark.take().is_some() {
            area.queue_draw();
        }
    }
}

fn exchange(message: Value) -> Option<Value> {
    let socket = gio::Socket::new(
        gio::SocketFamily::Unix,
        gio::SocketType::Seqpacket,
        gio::SocketProtocol::Default,
    )
    .ok()?;
    socket.set_timeout(1);
    let address = gio::UnixSocketAddress::new(Path::new("/run/redmiaiq/control.sock"));
    gio::prelude::SocketExt::connect(&socket, &address, gio::Cancellable::NONE).ok()?;
    let bytes = serde_json::to_vec(&message).ok()?;
    if socket.send(&bytes, gio::Cancellable::NONE).ok()? != bytes.len() {
        return None;
    }
    let mut buf = [0; 8192];
    let n = socket.receive(&mut buf[..], gio::Cancellable::NONE).ok()?;
    serde_json::from_slice(&buf[..n]).ok()
}

async fn request(message: Value) -> Option<Value> {
    gio::spawn_blocking(move || exchange(message))
        .await
        .ok()
        .flatten()
}

async fn track(indicator: &Indicator, serial: u64, x: u16, y: u16) -> Option<State> {
    let status = request(json!({"action": "status"})).await?;
    let frame = &status["frame"];
    if frame["sensor"] != "gc08a3"
        || frame["auto"].as_u64()? & 4 == 0
        || indicator.serial.get() != serial
    {
        return None;
    }
    let stream = frame["stream"].as_u64()?;
    let reply = request(json!({
        "action": "focus", "sensor": "gc08a3", "stream": stream, "x": x, "y": y
    }))
    .await?;
    let id = reply["request"].as_u64()?;
    let start = Instant::now();
    while start.elapsed() < Duration::from_secs(5) {
        glib::timeout_future(Duration::from_millis(90)).await;
        if indicator.serial.get() != serial {
            return None;
        }
        let status = request(json!({"action": "status"})).await?;
        let frame = &status["frame"];
        if frame["stream"] != stream || frame["af"]["request"] != id {
            return None;
        }
        match frame["af"]["state"].as_str()? {
            "locked" => return Some(State::Locked),
            "searching" => (),
            _ => return Some(State::Failed),
        }
    }
    Some(State::Failed)
}

fn on_control(overlay: &gtk::Overlay, x: f64, y: f64) -> bool {
    let mut picked = overlay.pick(x, y, gtk::PickFlags::INSENSITIVE);
    while let Some(widget) = picked {
        if widget == *overlay {
            return false;
        }
        if widget.is::<gtk::Button>()
            || widget.is::<gtk::MenuButton>()
            || widget.is::<adw::ToggleGroup>()
            || widget.is::<super::CameraControls>()
        {
            return true;
        }
        picked = widget.parent();
    }
    true
}

pub(super) fn attach(view: &aperture::Viewfinder, bin: &super::FlashBin) {
    let Some(overlay) = bin.parent().and_downcast::<gtk::Overlay>() else {
        return;
    };
    let area = gtk::DrawingArea::new();
    area.set_can_target(false);
    area.set_accessible_role(gtk::AccessibleRole::Presentation);
    overlay.add_overlay(&area);
    let indicator = Rc::new(Indicator::default());
    let draw = indicator.clone();
    let preview = view.downgrade();
    area.set_draw_func(move |_, cr, w, h| {
        let Some(mark) = draw.mark.get() else { return };
        let Some(v) = preview.upgrade() else { return };
        let Some(p) = Preview::fit(w.into(), h.into(), v.aspect_ratio()) else {
            return;
        };
        let r = (p.width.min(p.height) / 15.).clamp(16., 38.);
        let Some(mount) = v.yunluo_mount() else {
            return;
        };
        let (u, v) = mount.map(mark.x as f64 / 65535., mark.y as f64 / 65535.);
        let cx = p.left + p.width * u;
        let cy = p.top + p.height * v;
        cr.rectangle(p.left, p.top, p.width, p.height);
        cr.clip();
        cr.translate(cx, cy);
        // Four short corners leave the subject visible, even at the image edge.
        for _ in 0..4 {
            cr.move_to(r * 0.45, -r);
            cr.line_to(r, -r);
            cr.line_to(r, -r * 0.45);
            cr.rotate(std::f64::consts::FRAC_PI_2);
        }
        match mark.state {
            State::Locked => {
                cr.move_to(-6., 0.);
                cr.line_to(-1., 5.);
                cr.line_to(8., -5.);
            }
            State::Failed => {
                cr.move_to(-5., -5.);
                cr.line_to(5., 5.);
                cr.move_to(-5., 5.);
                cr.line_to(5., -5.);
            }
            State::Searching => (),
        }
        cr.set_line_join(gtk::cairo::LineJoin::Round);
        cr.set_line_cap(gtk::cairo::LineCap::Round);
        cr.set_source_rgba(0., 0., 0., 0.65);
        cr.set_line_width(4.);
        let _ = cr.stroke_preserve();
        match mark.state {
            State::Searching => cr.set_source_rgb(1., 0.81, 0.2),
            State::Locked => cr.set_source_rgb(0.35, 1., 0.55),
            State::Failed => cr.set_source_rgb(1., 0.38, 0.28),
        }
        cr.set_line_width(2.);
        let _ = cr.stroke();
    });

    let clear = indicator.clone();
    area.connect_unmap(move |area| clear.clear(area));
    let reset = indicator.clone();
    let weak_area = area.downgrade();
    view.connect_camera_notify(move |_| {
        if let Some(area) = weak_area.upgrade() {
            reset.clear(&area);
        }
    });

    // The camera controls form a transparent full-window overlay above
    // Aperture. Observe unclaimed taps, never grab a button or a drag.
    let click = gtk::GestureClick::new();
    click.set_button(gtk::gdk::BUTTON_PRIMARY);
    click.set_propagation_phase(gtk::PropagationPhase::Capture);
    let pressed = Rc::new(Cell::new(None));
    let start = pressed.clone();
    click.connect_pressed(move |_, _, x, y| start.set(Some((x, y))));
    let cancel = pressed.clone();
    click.connect_stopped(move |_| cancel.set(None));
    let preview = view.downgrade();
    click.connect_released(move |gesture, _, x, y| {
        let Some((x0, y0)) = pressed.take() else {
            return;
        };
        let Some(overlay) = gesture.widget().and_downcast::<gtk::Overlay>() else {
            return;
        };
        if (x - x0).hypot(y - y0) > 12.
            || on_control(&overlay, x, y)
            || on_control(&overlay, x0, y0)
        {
            return;
        }
        let Some(v) = preview.upgrade() else { return };
        let Some(camera) = v.camera() else { return };
        if camera.yunluo_sensor() != Some("gc08a3") {
            return;
        }
        let Some(p) = Preview::fit(area.width().into(), area.height().into(), v.aspect_ratio())
        else {
            return;
        };
        let Some(mount) = v.yunluo_mount() else {
            return;
        };
        let Some((tx, ty)) = p.target(x, y, mount) else {
            return;
        };
        indicator.clear(&area);
        let serial = indicator.serial.get();
        let mark = Mark {
            x: tx,
            y: ty,
            state: State::Searching,
        };
        indicator.mark.set(Some(mark));
        area.queue_draw();
        let indicator = indicator.clone();
        let weak_area = area.downgrade();
        glib::spawn_future_local(async move {
            // Coalesce rapid taps before a socket transaction reaches the motor.
            glib::timeout_future(Duration::from_millis(50)).await;
            if indicator.serial.get() != serial {
                return;
            }
            let state = track(&indicator, serial, tx, ty)
                .await
                .unwrap_or(State::Failed);
            if indicator.serial.get() != serial {
                return;
            }
            let Some(area) = weak_area.upgrade() else {
                return;
            };
            indicator.mark.set(Some(Mark { state, ..mark }));
            area.queue_draw();
            glib::timeout_future(Duration::from_millis(900)).await;
            if indicator.serial.get() == serial {
                indicator.clear(&area);
            }
        });
    });
    overlay.add_controller(click);
}
