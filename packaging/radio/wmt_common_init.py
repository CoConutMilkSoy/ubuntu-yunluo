import os, fcntl, pathlib, time
P=pathlib.Path
if (P('/sys/bus/platform/devices/18002000.consys/driver').resolve().name!='mtk_wmt' or P('/dev/stpwmt').exists()):
    raise SystemExit('Unexpected platform or WMT already initialized')
fd=os.open('/dev/wmtdetect',os.O_RDWR)
try:
    chip=fcntl.ioctl(fd,0x80047703,0)
    print('SOC_ID',hex(chip),flush=True)
    if chip!=0x6789:raise SystemExit('unexpected SoC')
    marker=os.open('/run/yun-radio/common-init.attempt',os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600)
    os.close(marker)
    if fcntl.ioctl(fd,0x40047701,chip)!=0:raise SystemExit('chip selection failed')
    rc=fcntl.ioctl(fd,0x80047704,chip)
    print('MODULE_INIT',rc,flush=True)
    if rc:raise SystemExit('initialization failed')
finally:os.close(fd)
time.sleep(1)
print('stpwmt present:',P('/dev/stpwmt').is_char_device())
