# SPDX-License-Identifier: GPL-3.0-only
"""Check the PD buffer profiles of the shipping L83 HAL, not generic sensor specs."""
import struct

from firmware import Library, call, check, result, u64


def probe_pdaf(folder):
    lib = Library(folder, "libcamera.custom.pd_buf_mgr")

    def hook(cpu, pc, size, data):
        name = lib.plt[pc].name
        if name in ("aaa_testLog", "__android_log_print"):
            result(cpu, int(logging and name == "aaa_testLog"))
        else:
            lib.memory(cpu, pc, size, data)

    cpu = lib.emulator(hook)
    tables = {}
    for name in ("main", "sub", "main2", "sub2", "main3"):
        addr, size = lib.objects["PDList_" + name]
        check(size == 32 * 8, "unexpected PD table size")
        tables[name] = [(sensor, kind) for sensor, kind in
                        struct.iter_unpack("<II", cpu.mem_read(addr, size)) if sensor or kind]
    check(tables["main"] == [(0x486, 4)] and not any(
        value for name, value in tables.items() if name != "main"), "unknown PD profile")
    # Relocate only the PDList pointers used by GetPDBuf_Type. Unknown
    # relocations or a changed library fail closed at the digest check.
    for offset, kind, name, addend in lib.packed_rela():
        if name.startswith("PDList_"):
            check(kind in (257, 1025), "expected ABS64 or GLOB_DAT")
            cpu.mem_write(offset, u64(lib.objects[name][0] + addend))
    lookup = lib.functions["GetPDBuf_Type(unsigned int, unsigned int)"][0]
    for logging in (False, True):
        # A positive control detects broken relocation or a stubbed lookup.
        check(call(cpu, lookup, 1, 0x486) == 4, "missing PD positive control")
        check(call(cpu, lookup, 1, 0x08A3) == 0, "GC08A3 has a PD profile")
        check(call(cpu, lookup, 2, 0x0846) == 0, "HI846 has a PD profile")
        for cls in ("PDBufMgr", "PDBufMgrOpen"):
            factory = lib.functions[cls + "::createInstance(SPDProfile_t&)"][0]
            check(call(cpu, factory, 0x800000) == 0, "non-null PD manager")
    print("L83 PD buffers: GC08A3=0 HI846=0 control(0x0486)=4")
    return {"tables": tables, "gc08a3": 0, "hi846": 0}
