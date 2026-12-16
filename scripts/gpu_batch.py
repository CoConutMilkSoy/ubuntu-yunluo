from panel_serial import cmd,P
import sys,re,hashlib
order=P('logs/gpu-order.txt').read_text().splitlines();assert len(order)==19
for n in order[int(sys.argv[1]):int(sys.argv[2])]:
 assert re.fullmatch('[a-z0-9_-]+[.]ko',n);f='/dev/shm/yun-gpu/'+n;k=n[:-3].replace('-','_');h=hashlib.sha256((P('extracted/gpu')/n).read_bytes()).hexdigest();s=cmd(f'if test -d /sys/module/{k}; then echo MODALREADY; elif test "$(sha256sum {f} |cut -d" " -f1)" = {h}; then insmod {f} && echo MOD\'\'OK; fi');assert 'MODOK' in s or '\nMODALREADY' in s,n
cmd('cat /sys/class/thermal/thermal_zone0/temp; systemctl is-active yunluo-console.service; dmesg |grep -Ei "gpufreq|gpueb|sspm|mali|GED:" |cut -c1-140|tail -6')
