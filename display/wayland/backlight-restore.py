from pathlib import Path
import time
panel=Path('/sys/class/drm/card0-DSI-1');led=Path('/sys/class/leds/lcd-backlight');b=led/'brightness';state=Path('/sys/kernel/debug/dri/0/state')
def on():return (panel/'enabled').read_text().strip()=='enabled' and (panel/'dpms').read_text().strip()=='On'
def mode():
 if not on():return None
 try:return next((s for s in state.read_text().splitlines() if 'mode: "1200x2000"' in s),'on')
 except OSError:return 'on'
last=None
while True:
 try:
  current=mode()
  if current and current!=last:
   time.sleep(.6)
   if mode()!=current:continue
   original=int(b.read_text()); maximum=int((led/'max_brightness').read_text())
   if 1<original<=maximum:
    tmp=max(1,original*3//4)
    try:b.write_text(str(tmp));time.sleep(.15)
    finally:
     if int(b.read_text())==tmp and on():b.write_text(str(original))
    print('reapplied brightness',original,flush=True)
  last=current
 except (OSError,ValueError):last=None
 time.sleep(1)
