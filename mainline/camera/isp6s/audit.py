#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Reproduce ISP6s preview coefficients and a complete local hardware inventory."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import struct
import sys

from fields import Interpolation
from firmware import Library, check
from managers import Managers
from pdaf import probe_pdaf
from photometry import Highlights, color_tables, metering
from scenes import Sensor, MappingOracle
from tiles import ROOT, Tiler, cq_table, verify_soc_mask

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from profiles import job, shading_tile

# A sample is one NVRAM entry. The instance is the HW path within a manager.
GROUPS = {
    "obc": ("OBC", 3, 19), "dm": ("DM", 1, 24), "ynr": ("YNR", 0, 52),
    "bpc": ("BPC_BPC", 3, 18),
    "ee": ("EE", 0, 34), "cnr": ("CNR_CNR", 0, 29), "abf": ("CNR_ABF", 0, 10),
    "ccr": ("CNR_CCR", 0, 12),
}
# Topology, DMA dependencies, and pixel formats have to match the TDR.
# The sensor black level is handled by the separate RAW8 control.
FIXED = {
    "DM_BYP", "DM_RCCC_EN", "YNR_LCE_LINK", "YNR_SKIN_LINK", "YNR_VIDEO_MODE",
    "YNR_IMPL_MODE", "YNR_LBIT_MODE", "YNR_SL2_LINK", "YNR_LP_MODE", "YNR_TBL_PRC",
    "YNR_TABLE_EN", "YNR_ENY", "YNR_ENC", "YNR_FLT_C", "OBC_POSTTUNE_EN",
    "OBC_GRAY_MODE", "OBC_LUMA_MODE", "LDNR_SL_EN", "CNR_CNR_SCALE_MODE",
    "CNR_CNR_SL2_LINK", "CNR_MODE", "CNR_LBIT_MODE", "CNR_VIDEO_MODE", "CNR_BPC_EN",
    "CNR_CNR_ENC", "CNR_BPC_SL2_LINK", "CNR_CCR_EN", "CNR_CCR_SL2_LINK",
    "EE_GLUT_LINK_EN", "EE_CE_SLMOD_EN",
}


def layout(managers, fields):
    out = {}
    for name, (key, instance, count) in GROUPS.items():
        manager = key.split("_")[0]
        offsets = managers.offsets(manager, instance, key, count)
        if key == "OBC":
            offsets = offsets[:15]
        writable = {}
        for field, (word, low, width) in fields[key].items():
            if word >= len(offsets) or not offsets[word] or field in FIXED:
                continue
            if name == "bpc" and not 1 <= word <= 14:
                continue
            writable[field] = [word, low, width]
        out[name] = {"offsets": offsets, "fields": writable}
    return out


def preview_registers(managers, sensor, highlights):
    regs = {}
    for module, idx in [("BPC", 3), ("HLR", 1), ("CNR", 0), ("EE", 0),
                        ("SLK", 3), ("SLK", 4), ("NDG", 1)]:
        groups = {"BPC": ["BPC_BPC", "BPC_CT", "BPC_PDC"],
                  "CNR": ["CNR_CNR", "CNR_CCR", "CNR_ABF"],
                  "NDG": [], "SLK": []}.get(module, [module])
        inputs = {name: sensor.preview(name)[0] for name in groups}
        if module == "HLR":
            inputs["HLR"] = highlights.registers(55, 5000)
        rc, writes, _ = managers.run(module, "apply_P2", idx, inputs=inputs)
        check(rc and writes and not regs.keys() & writes.keys(), module)
        regs.update(writes)
    check(regs[0x2100] == 0x80000000, "BPCI/PDAF unsupported on this path")
    check(regs[0x63C0] & 0x1037 == 0x33 and regs[0x6480] & 1 and regs[0x6204] & 3 == 1,
          "CNR/EE geometry mismatch")
    return {hex(k): v for k, v in sorted(regs.items()) if v}


def coefficients(sensor):
    data = {"iso": sensor.iso[0]}
    for name, (key, instance, words) in GROUPS.items():
        records, iso = sensor.preview(key)
        check(len(records) == len(iso) * words * 4, f"bad ISO axis for {key}")
        rows = list(struct.iter_unpack(f"<{words}I", records))
        # CNR subgroups can use the second (12-point) axis. Preserve it.
        data[name] = {"iso": iso, "rows": rows}
    lut, axis = sensor.preview("YNR_TBL")
    data["ynr_lut"] = {"iso": axis, "rows": list(struct.iter_unpack("<256I", lut))}
    data["ccm"] = color_tables(sensor)
    data["metering"] = metering(sensor)
    gamma, _ = sensor.preview("GMA")
    data["gamma"] = [v & 1023 for v in struct.unpack_from("<192I", gamma)]
    data["indices"] = {name: sensor.query(name)[0] for name in sensor.modules if sensor.query(name)}
    return data


def write_fixture(name, doc, update):
    text = json.dumps(doc, sort_keys=True, separators=(",", ":"))
    # Keep individual coefficient records on their own diffable lines.
    text = text.replace("],[", "],\n[").replace('},"', '},\n"') + "\n"
    path = HERE / name
    if update:
        path.write_text(text)
    else:
        check(path.read_text() == text, f"{name}: different from the checked-in result")
    print(name, sha256(text.encode()).hexdigest()[:16], flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vendor", type=Path)
    parser.add_argument("--out", type=Path, default=ROOT / "build/mainline/isp6s")
    parser.add_argument("--update", action="store_true", help="regenerate versioned fixtures")
    args = parser.parse_args()
    args.out.mkdir(exist_ok=True, parents=True)
    lib = Library(args.vendor, "libcam.isptuning")
    managers = Managers(lib)
    probe = Interpolation(lib)
    fields = {key: probe.decode(key) for key in sorted(probe.funcs)}
    spec = layout(managers, fields)
    print(f"Interpolation: {sum(map(len, fields.values()))} fields, "
          f"{sum(len(s['fields']) for s in spec.values())} mapped on the preview path")
    write_fixture("preview.json", spec, args.update)
    tiler = Tiler(args.vendor)
    verify_soc_mask(args.vendor)
    cq = cq_table(args.vendor)
    configs = tiler.input_layout()
    print(f"TPIPE: {len(configs)} inputs, {len(cq)} CQ slots")
    report = {"interpolation": fields, "tpipe": configs, "command_queue": cq,
              "pdaf": probe_pdaf(args.vendor)}
    selected = []
    for slot, name in enumerate(("gc08a3", "hi846")):
        sensor = Sensor(args.vendor, name)
        matches = MappingOracle(sensor).verify()
        report[name] = sensor.report()
        report[name]["verified_queries"] = matches
        report[name]["managers"] = managers.report(sensor)
        stages = report[name]["managers"]
        dispatch = sum(len({call["method"] for call in m["apply"]}) for m in stages.values())
        print(f"{name}: {len(sensor.records)} NVRAM groups, {matches} scene matches, "
              f"{len(stages)} managers, {dispatch} dispatch paths")
        check(dispatch == 60 and len(stages) == 45, "incomplete manager coverage")
        _, _, original = job(slot)
        entry = coefficients(sensor)
        highlights = Highlights(args.vendor, sensor)
        entry["hlr"] = highlights.table
        entry["static"] = preview_registers(managers, sensor, highlights)
        for shading in (False, True):
            baseline = tiler.generate(slot, shading, False)
            expected = [shading_tile(t) if shading else list(t) for t in original]
            check(baseline == expected, "baseline TDR")
            tiles = tiler.generate(slot, shading, True)
            check(len(tiles[0]) == (57 if shading else 51), "detail TDR")
            suffix = "shading" if shading else "plain"
            entry[suffix] = tiles
            report[name]["tdr_" + suffix] = tiler.fields.copy()
        selected.append(entry)
    report_path = args.out / "isp6s.json"
    report_path.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")
    write_fixture("records.json", selected, args.update)
    print("Local ISP inventory", report_path)


if __name__ == "__main__":
    main()
