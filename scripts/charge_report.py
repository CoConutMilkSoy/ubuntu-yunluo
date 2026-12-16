from lvts_serial import cmd,P
import csv,statistics,itertools,re,hashlib
from contextlib import redirect_stdout
import io
with redirect_stdout(io.StringIO()):
 s=cmd('wc -l </tmp/charge1.csv');n=int(re.search(r'(?m)^\s*(\d+)\s*$',s)[1]);assert 0<n<=1201
 raw=cmd(f'head -n {n} /tmp/charge1.csv');data=raw[raw.index('uptime,'):].split('ENDLVTS')[0].replace('\r','').strip()+'\n';assert hashlib.sha256(data.encode()).hexdigest() in cmd(f'head -n {n} /tmp/charge1.csv | sha256sum')
p=P(f'logs/charge-{n}.csv');p.write_text(data);rows=list(csv.DictReader(p.open()));assert len(rows)==n-1 and all(len(r)==16 and None not in r.values() for r in rows);print(p,len(rows))
for key,g in itertools.groupby(rows,lambda r:r['online']):
 a=list(g);print('online',key,'n',len(a),'seconds',round(float(a[-1]['uptime'])-float(a[0]['uptime']),1),'status',set(r['status'] for r in a),'chip',set(r['chip_status'] for r in a),'mA mean',round(statistics.mean(int(r['bat_uA']) for r in a)/1000,1),'car',a[0]['car'],a[-1]['car']);print('first',list(a[0].values()))
for k in ['notify','health','timer','temp_dC','limit_uA']:print(k,set(r[k] for r in rows))
