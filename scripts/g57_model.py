from pathlib import Path as P
import re,difflib
base=P('kernel/vic/drivers/gpu/drm/panfrost');dst=P('out/panfrost-g57/panfrost');patch=[]
def save(name,text):
 old=(base/name).read_text();(dst/name).write_text(text);patch.extend(difflib.unified_diff(old.splitlines(True),text.splitlines(True),'a/'+name,'b/'+name))
# Model data: upstream Linux v6.12 drivers/gpu/drm/panfrost, GPL-2.0
for cat,names in [('features','IDVS_GROUP_SIZE CLEAN_ONLY_SAFE'),('issues','TTRX_2968_TTRX_3162 TTRX_3076 TTRX_3485')]:
 name='panfrost_'+cat+'.h';s=(base/name).read_text();prefix='HW_'+cat[:-1].upper()+'_';new=[prefix+x for x in names.split()];marker='\tHW_ISSUE_END' if cat=='issues' else '};';s=s.replace(marker,''.join('\t'+x+',\n' for x in new)+marker,1);assert len(re.findall('^\\s*'+prefix+'[A-Z0-9_]+,',s,re.M))<64
 flags=new[:2] if cat=='issues' else [prefix+x for x in 'JOBCHAIN_DISAMBIGUATION PWRON_DURING_PWROFF_TRANS XAFFINITY FLUSH_REDUCTION PROTECTED_MODE PROTECTED_DEBUG_MODE COHERENCY_REG AARCH64_MMU'.split()]+new
 decl='#define hw_'+cat+'_g57 ('+' | \\\n\t'.join('BIT_ULL('+x+')' for x in flags)+')\n'
 if cat=='issues':decl+='#define hw_issues_g57_r0p0 BIT_ULL('+new[-1]+')\n'
 s=s.replace('#define hw_'+cat+'_g31 ',decl+'\n#define hw_'+cat+'_g31 ',1);save(name,s)
for unit in ('gpu','job','mmu'):
 name='panfrost_'+unit+'.c';s=(base/name).read_text();old='platform_get_irq_byname(to_platform_device(pfdev->dev), "'+unit+'")';assert old in s;s=s.replace(old,'platform_get_irq_byname(to_platform_device(pfdev->dev),\n\t\tof_device_is_compatible(pfdev->dev->of_node, "mediatek,mali") ? "'+unit.upper()+'" : "'+unit+'")');s=s.replace('#include ', '#include <linux/of.h>\n#include ',1)
 if unit=='gpu':s=s.replace('GPU_REV(g31, 1, 0)),','GPU_REV(g31, 1, 0)),\n\tGPU_MODEL(g57, 0x9001, GPU_REV(g57, 0, 0)),\n\tGPU_MODEL(g57, 0x9003, GPU_REV(g57, 0, 0)),')
 save(name,s)
P('patches/panfrost-g57-model.diff').write_text(''.join(patch))
