"""Read the eight payloads from a built Windows launcher, compare optional inputs, and report SHA-256."""
import argparse
import hashlib
import json
import lzma
from pathlib import Path
import struct

NAMES = {101: "dinput8.dll", 102: "openxr_loader.dll", 103: "fc2vr_dlss_host64.exe",
         104: "nvngx_dlss.dll", 105: "fc2vr.ini", 106: "FC2JackalFixVR.asi", 107: "FC2JackalFix.ini", 109: "FC2VRCheck.exe"}


def resources(exe):
    data = Path(exe).read_bytes()
    def u16(at):
        return struct.unpack_from("<H", data, at)[0]
    def u32(at):
        return struct.unpack_from("<I", data, at)[0]
    pe = u32(0x3c)
    optional = pe + 24
    if data[pe:pe + 4] != b"PE\0\0" or u16(pe + 4) != 0x14c or u16(optional) != 0x10b:
        raise ValueError("Expected a Win32 launcher")

    def offset(rva, size):
        for i in range(u16(pe + 6)):
            section = optional + u16(pe + 20) + 40 * i
            va, raw_size, raw_offset = struct.unpack_from("<III", data, section + 12)
            if va <= rva and rva + size <= va + raw_size:
                pos = raw_offset + rva - va
                if pos + size <= len(data):
                    return pos
        raise ValueError("Resource outside the PE sections")

    table = offset(u32(optional + 112), 16)
    def children(relative):
        at = table + relative
        return dict(struct.iter_unpack("<II", data[at + 16:at + 16 + 8 * (u16(at + 12) + u16(at + 14))]))
    def directory(ref):
        if not ref & 0x80000000:
            raise ValueError("Missing resource directory")
        return children(ref & 0x7fffffff)

    entries = directory(children(0)[10])
    if set(entries) != set(NAMES):
        raise ValueError("Unexpected launcher payload IDs")
    result = {}
    for rid, ref in entries.items():
        langs = directory(ref)
        if len(langs) != 1:
            raise ValueError("Expected one payload language")
        entry = next(iter(langs.values()))
        rva, size = struct.unpack_from("<II", data, table + entry)
        pos = offset(rva, size)
        packed = data[pos:pos + size]
        expected = int.from_bytes(packed[5:13], "little")
        if not 0 < expected <= 256 * 1024 * 1024:
            raise ValueError("Invalid decoded resource size")
        decoded = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE, memlimit=256 * 1024 * 1024)
        payload = decoded.decompress(packed[:5] + b"\xff" * 8 + packed[13:], expected + 1)
        if len(payload) != expected or not decoded.eof or decoded.unused_data:
            raise ValueError(f"Corrupt payload {NAMES[rid]}")
        result[NAMES[rid]] = payload
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("launcher", type=Path)
    parser.add_argument("--expected", type=Path, help="folder containing all eight uncompressed build inputs")
    args = parser.parse_args()
    manifest = {}
    for name, data in resources(args.launcher).items():
        if args.expected and data != (args.expected / name).read_bytes():
            raise ValueError(f"Embedded payload differs from build input: {name}")
        manifest[name] = {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
    print(json.dumps({"launcher": args.launcher.name, "sha256": hashlib.sha256(args.launcher.read_bytes()).hexdigest(),
                      "resources": manifest}, indent=2))


if __name__ == "__main__":
    main()
