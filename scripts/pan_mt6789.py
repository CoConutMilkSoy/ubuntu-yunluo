from pathlib import Path as P
import subprocess as sp,shutil,difflib
src=P('out/panfrost-g57');dst=P('out/panfrost-mt6789');dst.mkdir(exist_ok=True);patch=[]
for sub in ['scheduler','panfrost']:
 (dst/sub).mkdir(exist_ok=True)
 for p in (src/sub).iterdir():
  if p.name=='Makefile' or (p.suffix in ('.h','.c') and not p.name.endswith('.mod.c')):shutil.copy(p,dst/sub/p.name)
shutil.copy(src/'Makefile',dst/'Makefile')
def save(n,s):
 p=dst/'panfrost'/n;patch.extend(difflib.unified_diff(p.read_text().splitlines(True),s.splitlines(True),'a/'+n,'b/'+n));p.write_text(s)
def read(n):return (src/'panfrost'/n).read_text()
s=read('panfrost_gpu.c');s=s.replace('if (panfrost_has_hw_feature(pfdev, HW_FEATURE_TLS_HASHING))','if (panfrost_has_hw_issue(pfdev, HW_ISSUE_TTRX_2968_TTRX_3162))\n\t\tquirks |= SC_VAR_ALGORITHM;\n\n\tif (panfrost_has_hw_feature(pfdev, HW_FEATURE_TLS_HASHING))');s=s.replace('if (quirks)\n\t\tgpu_write(pfdev, GPU_JM_CONFIG','if (panfrost_has_hw_feature(pfdev, HW_FEATURE_IDVS_GROUP_SIZE))\n\t\tquirks |= JM_DEFAULT_IDVS_GROUP_SIZE << JM_IDVS_GROUP_SIZE_SHIFT;\n\n\tif (quirks)\n\t\tgpu_write(pfdev, GPU_JM_CONFIG');a=s.index('\tquirks = gpu_read(pfdev, GPU_L2_MMU_CONFIG)');b=s.index('\tquirks = 0;',a);s=s[:a]+'\t/* G57: keep platform L2 settings as in upstream v6.12. */\n'+s[b:];save('panfrost_gpu.c',s)
s=read('panfrost_regs.h');macros=[l for l in P('downloads/pan612/panfrost_regs.h').read_text().splitlines() if l.startswith('#define ') and l.split()[1] in ('SC_VAR_ALGORITHM','JM_DEFAULT_IDVS_GROUP_SIZE','JM_IDVS_GROUP_SIZE_SHIFT')];assert len(macros)==3;save('panfrost_regs.h',s.replace('#define GPU_ID\t','\n'.join(macros)+'\n#define GPU_ID\t',1))
s=read('panfrost_drv.c');a=s.index('static const struct of_device_id dt_match[]');b=s.index('MODULE_DEVICE_TABLE',a);s=s[:a]+'''static const struct of_device_id dt_match[] = {
 { .compatible = "mediatek,mali", .data = &default_data }, {}
};
'''+s[b:];s=s.replace('pfdev = devm_kzalloc','''if (!of_machine_is_compatible("mediatek,MT6789") ||
     !of_device_is_compatible(pdev->dev.of_node, "arm,mali-valhall"))
  return -ENODEV;
 pfdev = devm_kzalloc''',1);a=s.index('static const struct panfrost_compatible amlogic_data');b=s.index('static const struct of_device_id dt_match',a);s=s[:a]+s[b:];save('panfrost_drv.c',s)
s=read('panfrost_device.c');a=s.index('static int panfrost_clk_init');b=s.index('static void panfrost_pm_domain_fini',a);s=s[:a]+'''#include <gpufreq_v2.h>
/* Bring-up only: keep the vendor PM reference while the device is bound.
 * The devres action runs after IRQ handlers have been released. */
static void yun_release_power(void *data)
{
 if (gpufreq_power_control(POWER_OFF) < 0)
  dev_err(data, "vendor GPU power release failed\\n");
}
static int yun_acquire_power(struct panfrost_device *pfdev)
{
 int ret;
 if (!gpufreq_power_ctrl_enable()) return -EPROBE_DEFER;
 ret = gpufreq_power_control(POWER_ON);
 if (ret < 0) return ret;
 ret = devm_add_action_or_reset(pfdev->dev, yun_release_power, pfdev->dev);
 if (ret) return ret;
 return gpufreq_get_power_state() == POWER_ON ? 0 : -EIO;
}
''' +s[b:];a=s.index('\terr = panfrost_clk_init');b=s.index('\terr = panfrost_reset_init',a);s=s[:a]+''' err = yun_acquire_power(pfdev);
 if (err) return err;
''' +s[b:];s=s.replace('goto out_regulator;', 'return err;');a=s.index('out_regulator:');b=s.index('\treturn err;',a);s=s[:a]+s[b:];s=s.replace('\tpanfrost_devfreq_fini(pfdev);\n\tpanfrost_regulator_fini(pfdev);\n\tpanfrost_clk_fini(pfdev);','');save('panfrost_device.c',s)
with (dst/'panfrost/Makefile').open('a') as f:print('\nccflags-y += -I$(srctree)/drivers/gpu/mediatek/gpufreq/v2/include',file=f)
P('patches/pan-mt6789.diff').write_text(''.join(patch));exports=sp.check_output(['modprobe','--show-exports',str(P('extracted/gpu/mtk_gpufreq_wrapper.ko').resolve())],text=True)
with (dst/'vendor.symvers').open('w') as f:
 for l in exports.splitlines():
  crc,name=l.split()
  if name in ['gpufreq_power_control','gpufreq_power_ctrl_enable','gpufreq_get_power_state']:print(crc,name,'mtk_gpufreq_wrapper','EXPORT_SYMBOL','',sep='\t',file=f)
