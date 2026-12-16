from inspect_yunluo import b,v,u,align,unpack,files,cfg,Path
import hashlib,subprocess
root=Path(__file__).resolve().parents[1]
(root/'configs/lineage.config').write_text(cfg)
for name,img,parts in [('boot',b,[('kernel.gz',u(b,8)),('ramdisk.lz4',u(b,12)),('signature',u(b,1580))]),('vendor',v,[('ramdisk.lz4',u(v,24)),('device.dtb',u(v,2100)),('table',u(v,2112)),('bootconfig',u(v,2124))])]:
 folder=root/'extracted'/name;folder.mkdir(exist_ok=True)
 p=0;paths=[]
 for key,size in [('header',4096)]+parts+[('tail',len(img))]:
  if not size:continue
  part=folder/key;part.write_bytes(img[p:p+size]);paths.append(part);p+=size
  if key!='tail':
   pad=folder/(key+'.pad');pad.write_bytes(img[p:align(p)]);paths.append(pad);p=align(p)
 out=root/'out'/(name+'.roundtrip.img')
 with out.open('wb') as f:
  for path in paths:f.write(path.read_bytes())
 if out.read_bytes()!=img:raise ValueError(name)
 print(name,'roundtrip OK',hashlib.sha256(img).hexdigest())
 raw=unpack((folder/'ramdisk.lz4').read_bytes());(folder/'ramdisk.cpio').write_bytes(raw)
 with (folder/'contents.txt').open('w') as index:
  for x,data in files(raw):
   print(x,file=index)
   if x.startswith('lib/modules/') and len(Path(x).parts)==3 and Path(x).name.startswith(('modules.',)) or (x.startswith('lib/modules/') and x.endswith('.ko')):
    (root/'modules'/Path(x).name).write_bytes(data)
subprocess.run(['dtc','-I','dtb','-O','dts','-o',folder/'device.dts',folder/'device.dtb'],check=True)
