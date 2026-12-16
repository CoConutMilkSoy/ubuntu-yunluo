from lvts_serial import cmd
import re
z='/sys/class/thermal/thermal_zone0';g='/sys/module/yun_guard/parameters'
def numbers(c):return [int(x) for x in re.findall(r'(?m)^(-?\d+)\r?$',cmd(c))]
def sample():return numbers(f'cd {g}; cat level read_error qos_error last_mc /sys/devices/system/cpu/cpufreq/policy*/scaling_max_freq {z}/temp')
assert 'soc_max' in cmd(f'cat {z}/type') and numbers(f'cat {z}/trip_point_0_temp')==[113500]
a=sample();assert a[:3]==[0,0,0] and 0<a[6]<50000 and a[4:6]==[2000000,2200000]
try:
 for t,l,small,big in [(71000,1,1900000,2100000),(79000,2,1400000,1500000),(86000,3,500000,725000),(0,0,2000000,2200000)]:
  if t:
   s=cmd(f"setsid sh -c 'echo $$ >/tmp/guard-watch-{t}; sleep 4; echo 0 > {z}/emul_temp' </dev/null >/dev/null 2>&1 & sleep 1; kill -0 $(cat /tmp/guard-watch-{t}) && echo WATCH''OK")
   assert 'WATCHOK' in s
  try:
   cmd(f'echo {t} > {z}/emul_temp; sleep 2');a=sample();assert a[:3]==[l,0,0] and a[4:6]==[small,big] and (a[3]==a[6]==t if t else 0<a[3]<50000 and 0<a[6]<50000),a
   print('PASS',t,a,flush=True)
  finally:
   if t:cmd(f'echo 0 > {z}/emul_temp; sleep 2')
finally:
 cmd(f'echo 0 > {z}/emul_temp; sleep 2');a=sample();assert a[:3]==[0,0,0] and a[4:6]==[2000000,2200000] and 0<a[6]<50000
 assert numbers(f'cat {z}/trip_point_0_temp')==[113500];print('RESTORED',a)
cmd('/yun/battery; dmesg |grep yun_guard |tail -8')
