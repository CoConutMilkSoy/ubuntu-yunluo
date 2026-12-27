#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Split the verified L83 jobs into immutable hardware setup and editable IQ."""
from hashlib import sha256
import json
import math
from pathlib import Path
import struct
import sys

HERE = Path(__file__).resolve().parent
FACTORY = HERE.parents[1] / "packaging/camera"
HASHES = {
    "job0.bin": "644d0b3daa54a4084b08c7fe51e30fb1420d737b4b90cabec74e85e89c826c43",
    "job1.bin": "7317e5c292ea20ae101b2e18d436f38882346e7b3cfeb8e5abf8ea673dbdab77",
    "tuning.json": "0f41c73a2b190aec577ddfa435ad15afa3e2b209ce3d5862c8e9614a82d22483",
    "p2.json": "afda5cc4b9c53642efe93acf50be18f459520f091efa4e4ece4a2bf5c7b11da7",
}
SENSORS = ("gc08a3", "hi846")
EXPOSURE_STOPS = 5
# RKAIQ imx678_isp_cfg_normal.json LinearAeCtrl.DySetpoint. ExpLevel is the
# product of integration time in seconds, analogue gain and ISP digital gain.
AE_TARGET_CURVES = (
    ((0.0, 0.01, 0.02, 0.03, 0.049, 0.06125), (50.0, 48.0, 45.0, 37.0, 30.0, 20.0)),
    ((0.0, 0.01, 0.02, 0.03, 0.049, 0.06125), (48.0, 50.0, 52.0, 45.0, 32.0, 25.0)),
)


def fixture(name, digest):
    data = (HERE / "isp6s" / name).read_bytes()
    if sha256(data).hexdigest() != digest:
        raise ValueError(f"Unverified preview fixture {name}")
    return json.loads(data)


def verified(name):
    data = (FACTORY / name).read_bytes()
    if sha256(data).hexdigest() != HASHES[name]:
        raise ValueError(f"Unrecognised ISP6s layout in {name}")
    return data


def exposure_program(rows, stops=EXPOSURE_STOPS):
    """Pick logarithmically spaced exposure energies, preserving both endpoints."""
    def energy(row):
        microseconds, analogue, digital = row
        return microseconds * (analogue / 16) * digital

    if len(rows) < stops or stops < 2:
        raise ValueError("Not enough factory exposure rows")
    energies = [energy(row) for row in rows]
    first, last = energies[0], energies[-1]
    if not (0 < first < last and len(set(energies)) >= stops):
        raise ValueError("Exposure energy must increase")
    chosen = []
    previous = -1
    for stop in range(stops):
        target = first * (last / first) ** (stop / (stops - 1))
        index = min(range(previous + 1, len(rows)),
                    key=lambda i: abs(math.log(energies[i] / target)))
        chosen.append(rows[index])
        previous = index
    if chosen[-1] != rows[-1]:
        raise ValueError("Last exposure stop must be the factory maximum")
    return chosen


def job(slot):
    data = verified(f"job{slot}.bin")
    cq = list(struct.iter_unpack("<II", data[:1208]))
    if len(data) != 50768 or cq.pop() != (0x1C000000, 0):
        raise ValueError("Bad CQ terminator or size")
    for cmd, offset in cq:
        if (cmd, offset) == (0x04004184, 0):
            continue
        count = 1 + ((cmd >> 16) & 1023)
        if not offset or offset % 4 or offset + 4 * count > 0xC000:
            raise ValueError("CQ buffer span")
        if cmd != (0x40001000 + offset) | ((count - 1) << 16):
            raise ValueError("CQ destination")
    regs = struct.unpack_from("<12288I", data, 1208)
    tiles = list(struct.iter_unpack("<34I", data[1208 + 0xC000:]))
    end = 0
    for tile in tiles:
        out, osize, _, src, isize = tile[15:20]
        if out != end or osize >> 16 != 1223 or isize >> 16 != 1223:
            raise ValueError("Bad output boundary")
        end += (osize & 65535) + 1
        if src + (isize & 65535) >= 1632:
            raise ValueError("Bad IMGI span")
    if end != 3264 or regs[0x1058 // 4] != 0x30000012 + slot:
        raise ValueError("IMG3O stride or Bayer phase")
    return cq, regs, tiles


def profile(slot, regs, records, layout):
    t = json.loads(verified("tuning.json"))[slot]
    p = json.loads(verified("p2.json"))[slot]
    if t["sensor"] != SENSORS[slot] or t["sensor"] != p["sensor"]:
        raise ValueError("IQ sensor mismatch")
    for pairs in p["modules"].values():
        for offset, value in pairs:
            if regs[offset // 4] != value:
                raise ValueError(f"Factory job differs at {offset:#x}")
    for gains, preset in zip(t["awb"], p["presets"], strict=True):
        r, g, b = gains
        ir, ig, ib = (round(512 ** 2 / x) for x in gains)
        pairs = dict(preset["OBC"] + preset["WB"])
        if [pairs[a] for a in (0x2244, 0x2248, 0x224C, 0x2250, 0x2380, 0x2384)] != [
                b << 16 | r, g, ib << 16 | ir, ig, g << 16 | b, r << 16 | g]:
            raise ValueError("OBC/WB conversion")
    if any(regs[0x30C0 // 4 + i] != y * 0x100401 for i, y in enumerate(t["gamma"])):
        raise ValueError("GGM channel packing")
    meter = records["metering"]
    if (meter["exposures"] != len(t["exposure"]) or meter["target"] != t["target"] or
            meter["awb"] != t["awb"] or meter["focus"] != t["focus"] or
            records["ccm"]["matrices"] != t["ccm"]):
        raise ValueError("Preview scene disagrees with sensor defaults")
    iq = {
        "version": 1, "sensor": t["sensor"], "mode": "1632x1224",
        "ae": {
            "target": t["target"], "program": exposure_program(t["exposure"]),
            "max_bv": meter["max_bv"],
            "curve": {
                "exp_level_us": [round(x * 1_000_000) for x in AE_TARGET_CURVES[slot][0]],
                "setpoint_q8": [round(y * 256) for y in AE_TARGET_CURVES[slot][1]],
            },
        },
        "awb": {"illuminants": t["awb"], "calibrate": True, "cct": meter["cct"]},
        "af": {"positions": t["focus"]},
        "lsc": {"source": "eeprom", "ratio": 32},
        "black": t["black"],
        "black_delta": [[v - (1 << 22) + 16 * t["black"] for v in row[15:19]]
                        for row in records["obc"]["rows"]],
        "ccm": {"auto": True, "matrix": t["ccm"][0], **records["ccm"]},
        "hlr": records["hlr"],
        "auto_slopes": True,
        "gamma": records["gamma"],
        "iso": records["iso"],
        "ynr_lut": records["ynr_lut"]["rows"],
    }
    if len({tuple(row) for row in iq["ynr_lut"]}) == 1:
        iq["ynr_lut"] = iq["ynr_lut"][:1]
    for name, spec in layout.items():
        iq[name] = {}
        for field, (i, shift, width) in spec["fields"].items():
            values = [(row[i] >> shift) & ((1 << width) - 1) for row in records[name]["rows"]]
            if len(set(values)) == 1:
                iq[name][field] = values[0]
            else:
                if records[name]["iso"] != iq["iso"]:
                    raise ValueError(f"Separate ISO axis needed for {field}")
                iq[name][field] = values
    return iq


def shading_tile(tile):
    """IMGCI fetch and local LSC cell coordinates, in TPIPE emit order."""
    start = tile[18]
    end = start + (tile[19] & 65535) + 1
    first = min(13, (start // 2) // 58)
    last = min(13, ((end - 1) // 2) // 58)
    offset = first * 96
    length = (last - first + 1) * 96
    if offset + length > 1344:
        raise ValueError("IMGCI table overflow")
    # The two extra header fields describe the IMGCI input and LSC geometry.
    data = list(tile)
    data[0] |= 0x6000
    data[2] |= 0x21000
    data[18:18] = [offset, (13 << 16) | (length - 1)]
    # IMGI includes extra input overlap. The LSC stage sees a different
    # crop after unpacking, measured on the three stock 1632-wide tiles.
    lsc_start = {0: 0, 668: 338, 1352: 679}[start]
    data[22:22] = [(43 << 16) | 58, lsc_start - 58 * first,
                   (13 << 16) | (last - first), (53 << 16) | (62 if last == 13 else 58)]
    return data


def emit_words(values):
    for i in range(0, len(values), 8):
        print("\t\t" + ", ".join(hex(v) for v in values[i:i + 8]) + ",")


def slopes():
    """Interpolators derive slopes *after* the ISO-dependent control points."""
    # output, x, y, segments, fixed-point scale, signed maximum
    for out, x, y, count, scale, peak in (
        ("YNR_Y_SCALE_SP", "YNR_Y_CPX", "YNR_Y_SCALE_CPY", 8, 128, 15),
        ("YNR_C_SCALE_SP", "YNR_C_CPX", "YNR_C_SCALE_CPY", 3, 128, 15),
        ("YNR_TBL_GAIN_SP", "YNR_TBL_CPX", "YNR_TBL_GAIN_CPY", 3, 128, 15),
        ("YNR_SL2_SP", "YNR_SL2_X", "YNR_SL2_GAIN", 3, 128, 15),
        ("YNR_Y_ACT_SP", "YNR_Y_ACT_CPX", "YNR_Y_ACT_CPY", 3, 128, 31),
        ("YNR_Y_HF_ACT_SP", "YNR_Y_HF_ACT_X", "YNR_Y_HF_ACT_Y", 4, 8, 31),
        ("YNR_Y_HF_LUMA_SP", "YNR_Y_HF_LUMA_X", "YNR_Y_HF_LUMA_Y", 2, 8, 31),
        ("CNR_CNR_Y_SCALE_SP", "CNR_CNR_Y_CPX", "CNR_CNR_Y_SCALE_CPY", 3, 128, 15),
        ("CNR_CNR_SL2_SP", "CNR_CNR_SL2_X", "CNR_CNR_SL2_GAIN", 3, 128, 31),
        ("CNR_BPC_SL2_SP", "CNR_BPC_SL2_X", "CNR_BPC_SL2_GAIN", 3, 128, 31),
        ("CNR_CCR_SL2_SP", "CNR_CCR_SL2_X", "CNR_CCR_SL2_GAIN", 3, 128, 31),
        ("CNR_CCR_Y_SP", "CNR_CCR_Y_CPX", "CNR_CCR_Y_CPY", 2, 32, 127),
        ("EE_GLUT_S", "EE_GLUT_X", "EE_GLUT_Y", 4, 16, 127),
    ):
        edge = out == "EE_GLUT_S"
        low = -128 if edge else 0 if out == "CNR_CCR_Y_SP" else -peak
        for i in range(count):
            # Smooth_CNR_CNR uses BPC gain3 - gain1 for the middle segment.
            end = 3 if out == "CNR_BPC_SL2_SP" and i == 1 else i + 1
            yield (out + str(i + edge), x + str(i) if i else "ZERO", x + str(i + 1),
                   y + str(i) if i or not edge else "ZERO", y + str(end), scale, low, peak)
    yield ("CNR_CCR_UV_GAIN_SP1", "CNR_CCR_UV_X1", "CNR_CCR_UV_X2",
           "CNR_CCR_UV_GAIN1", "CNR_CCR_UV_GAIN2", 32, 0, 1023)
    for i in range(2):
        yield (f"CNR_CCR_HUE_SP{i + 1}", f"CNR_CCR_HUE_X{2*i+1}", f"CNR_CCR_HUE_X{2*i+2}",
               "CNR_CCR_Y_CPY0", "CNR_CCR_Y_CPY1", 32, -128, 127)
        for channel in ("Y", "CX", "CY"):
            base = f"CNR_ABF_{channel}"
            yield (f"{base}_SP{i}", base + str(2*i), base + str(2*i+1),
                   "ZERO", "ONE", 511, 0, 255)


def apply_preview(cq, regs, records, layout):
    # Fixed module slots from VirDipDrvImp. No port or address can be set by IQ.
    modules = {55: (0x2100, 52), 61: (0x23C0, 19),
               114: (0x6200, 41), 115: (0x62C0, 12),
               119: (0x63C0, 60), 120: (0x64C0, 12), 121: (0x6500, 6)}
    for i, (off, words) in modules.items():
        cq[i] = (0x40001000 + off | ((words - 1) << 16), off)
    regs = list(regs)
    for key, val in records["static"].items():
        off = int(key, 0)
        if off % 4 or not any(a <= off < a + 4 * n for a, n in modules.values()):
            raise ValueError(f"Unmapped preview coefficient {off:#x}")
        regs[off // 4] = val
    for group in ("obc", "dm", "ynr"):
        for addr, value in zip(layout[group]["offsets"], records[group]["rows"][0]):
            if not addr:
                continue
            if addr == 0x4700:
                value &= ~(1 << 20)  # LCEI requires a separate statistics stream.
            if addr == 0x47fc:
                value &= ~1          # No face mask DMA on ordinary preview.
            regs[addr // 4] = value
    regs[0x2210 // 4] = regs[0x220C // 4] - 0x1000
    # libdip_postproc 0x3cdc8 / 0x3cee4 masks LDNR and AKS on this SoC.
    regs[0x1010 // 4] |= 0x410  # BPC, HLR
    regs[0x1018 // 4] |= 0x310000  # EE, CNR, NDG2
    regs[0x101C // 4] |= 0x6000000  # SLK3 / SLK4
    for off in (0x1010, 0x1014, 0x1018, 0x101C):
        regs[(off + 0x58) // 4] = regs[off // 4]
    for shading, size in (("plain", 51), ("shading", 57)):
        tiles = records[shading]
        if len(tiles) != 3 or any(len(t) != size for t in tiles):
            raise ValueError("unexpected enhanced TDR")
    return regs


def generate(dest):
    layout = fixture("preview.json", "909703b43bace852f647a439600e4ad724002f352fc3688bb939698de2c305b0")
    sources = fixture("records.json", "2431601d79736b71528235d613b88ef74cb5af826fefd255b82862bb6ca8aa5c")
    dest.mkdir(parents=True, exist_ok=True)
    print("/* SPDX-License-Identifier: GPL-2.0-only */")
    print("/* Generated from the two fixed, relocatable ISP6s preview jobs. */")
    descriptors = []
    for name, spec in layout.items():
        offsets = spec["offsets"]
        masks = [0] * len(offsets)
        for key, (i, low, width) in spec["fields"].items():
            mask = ((1 << width) - 1) << low
            if not offsets[i] or mask & masks[i] or mask > 0xFFFFFFFF:
                raise ValueError(f"{name} invalid IQ mask")
            masks[i] |= mask
            descriptors.append(f"\tIQ_FIELD({name}, {key}, {i}, {low}, {width}),")
        print(f"static const struct redmi_field {name}_fields[] = {{")
        for addr, mask in zip(offsets, masks):
            print(f"\t{{ {addr or 0:#06x}, {mask:#010x} }},")
        print("};")
    for slot, sensor in enumerate(SENSORS):
        cq, regs, _ = job(slot)
        records = sources[slot]
        iq = profile(slot, regs, records, layout)
        regs = apply_preview(cq, regs, records, layout)
        (dest / f"{sensor}.json").write_text(json.dumps(iq, indent=2) + "\n")
        print(f"static const struct redmi_job {sensor}_job = {{")
        print("\t.cq = {")
        for i, (cmd, offset) in enumerate(cq):
            if offset:
                print(f"\t\t[{i}] = {{ {cmd:#010x}, {offset:#06x} }},")
        print("\t},\n\t.regs = {")
        for i, value in enumerate(regs):
            if value:
                print(f"\t\t[{i:#06x}] = {value:#010x},")
        print("\t},\n\t.tiles = {")
        for tile in records["plain"]:
            print("\t{")
            emit_words(tile)
            print("\t},")
        print("\t},\n\t.lsc_tiles = {")
        for tile in records["shading"]:
            print("\t{")
            emit_words(tile)
            print("\t},")
        print("\t},\n};")
    print("static const struct redmi_job * const jobs[] = { &gc08a3_job, &hi846_job };")
    fields = {key: spec["fields"] for key, spec in layout.items()}
    (dest.parent / "iq-fields.h").write_text("\n".join(descriptors) + "\n")
    derived = list(slopes())
    (dest.parent / "iq-slopes.h").write_text("".join(
        "\tSLOPE(" + ", ".join(map(str, row)) + "),\n" for row in derived))
    fields["derived"] = [row[0] for row in derived]
    (dest / "fields.json").write_text(json.dumps(fields, separators=(",", ":")) + "\n")


if __name__ == "__main__":
    generate(Path(sys.argv[1]))
