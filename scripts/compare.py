from inspect_yunluo import b,v,u,align,files,unpack,Path
for name,orig in [('boot',b),('vendor_boot',v)]:
 ota=Path('extracted/ota-'+name+'.img').read_bytes()
 def split(img):
  if name=='boot':
   r=4096+align(u(img,8));return img[4096:4096+u(img,8)],dict(files(unpack(img[r:r+u(img,12)])))
  t=4096+align(u(img,24));return img[t:t+u(img,2100)],dict(files(unpack(img[4096:4096+u(img,24)])))
 x,a=split(orig);y,c=split(ota);diff=[k for k in a.keys()|c.keys() if a.get(k)!=c.get(k)];print(name,'kernel or dtb identical:',x==y,'file payload differences',len(diff),sorted(diff)[:10],'modules differing',sum(k.endswith('.ko') for k in diff))
