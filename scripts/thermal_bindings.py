from lvts_serial import cmd
cmd('cd /sys/class/thermal; cat thermal_zone0/temp thermal_zone0/mode; for c in cooling_device*; do echo $c $(cat $c/type); done')
cmd('for z in thermal_zone0 thermal_zone1 thermal_zone5; do echo $z; ls $z/ | grep -E "trip|cdev"; done')
cmd('for i in 0 6; do d=/sys/devices/system/cpu/cpu$i/of_node; echo $i; ls $d/ |grep -E "cooling|opp|capacity"; done')
cmd('for p in /sys/devices/system/cpu/cpufreq/policy*; do echo $p; cat $p/related_cpus $p/scaling_available_frequencies $p/scaling_max_freq; done')
cmd('dmesg |grep -iE "cpufreq|cpu.*cool|cooling.*cpu|energy model|lvts.*(fail|error)"|tail -8')
