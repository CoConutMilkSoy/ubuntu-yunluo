import fcntl,os,pathlib
P=pathlib.Path
if P('/sys/bus/platform/devices/18002000.consys/driver').is_symlink() or P('/dev/stpwmt').exists():raise SystemExit('already bound, skipping')
fd=os.open('/dev/wmtdetect',os.O_RDWR)
try:
 print('HW_INIT',fcntl.ioctl(fd,0x8004770a,0),flush=True)
 chip=fcntl.ioctl(fd,0x80047703,0);print('SOC_ID',hex(chip));assert chip==0x6789
finally:os.close(fd)
