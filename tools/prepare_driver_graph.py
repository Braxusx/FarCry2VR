"""Prepare a driving-sidearm archive pair from a supported retail copy. Inputs are read-only."""
import argparse
import copy
from collections import defaultdict
import hashlib
import struct
import xml.etree.ElementTree as ET
import zlib
from pathlib import Path

GRAPH_PATH = r"scripts\engine\objects\pawn\statemachine\vehicles.gosm.xml"
GRAPH_ID = zlib.crc32(GRAPH_PATH.encode("ascii"))
STOCK_GRAPH = "04227edeb541ee038e5b14ac09c4258838ecdd0387188e82684df600e67f8a45"
DRIVER_GRAPH = "301f15103d230e2d3e4403350d0a32c580a208fb24b918a78336ff0d1cce39bf"
STOCK_DATA = "9d96e203c61b50cf646c5b30a740ae3022ac646f291da63a485666134afc8b38"
STOCK_INDEX = "550fa0c114a8210eea176f40e83f4a3b16e5e44f79e04c4e81650b87d2bd83ce"
GROUP = "::Vehicles/Vehicles/"
STATE = GROUP + "States/"
PASSENGER = ["Passenger", "PassengerDrawWeapon", "PassengerFireBullets", "PassengerReloading",
             "PassengerJam", "PassengerTryUnJam", "PassengerUnJamSuccess", "PassengerExitHolster",
             "PassengerChangeSeatHolster"]


def require(condition, message):
    if not condition:
        raise ValueError(message)


def fingerprint(data):
    return hashlib.sha256(data).hexdigest()


def driver_graph(raw):
    require(fingerprint(raw) == STOCK_GRAPH, "Unsupported vehicle graph")
    root = ET.fromstring(raw)
    by_name = {node.get("FullName"): node for node in root}
    mapping = {STATE + p: STATE + "VRDriver" + p.removeprefix("Passenger") for p in PASSENGER}
    new = []
    for p in PASSENGER:
        node = copy.deepcopy(by_name[STATE + p])
        node.set("FullName", mapping[STATE + p])
        for child in node.iter():
            dest = child.get("Target")
            if dest in mapping:
                child.set("Target", mapping[dest])
            if (child.tag == "Parameter" and child.get("Name") == "animStateID"
                    and child.get("Value") == "Pawn_Generic_PassengerVehicle"):
                child.set("Value", "Pawn_Generic_DrivingVehicule")
        if p == "Passenger":
            for child in list(node):
                if child.tag == "Event" and child.get("Name") in {
                        "Try Auto Draw", "vehicle beautifier", "Check equipment mode", "try heal"}:
                    node.remove(child)
                elif child.tag == "Sink" and any(c.get("Signal") in {
                        "useied", "switchiedmode", "apply_syringe", "take_malaria_pill"} for c in child):
                    node.remove(child)
        new.append(node)

    holster = copy.deepcopy(new[-2])
    holster.set("FullName", STATE + "VRDriverHolster")
    holster.find("Connection").set("Target", STATE + "Driving")
    new.append(holster)
    names = [node.get("FullName") for node in new]
    for group in ["AttachedToVehicle", "VehicleBackups", "SittingGroup", "VehicleNoNearZ", "DriverActionMap"]:
        for name in names:
            by_name[GROUP + group].insert(0, ET.Element("StateRef", Path=name))
    for group in root.findall("Group"):
        if group.get("FullName") not in {GROUP + "PassengerAllowReload", GROUP + "PassengerAllowUnJam"}:
            continue
        clone = copy.deepcopy(group)
        clone.set("FullName", group.get("FullName").replace("Passenger", "VRDriver"))
        for child in clone.iter():
            for key in ["Path", "Target"]:
                if child.get(key) in mapping:
                    child.set(key, mapping[child.get(key)])
        root.append(clone)
    for suffix in ["CanExitVehicle", "CanChangeSeat"]:
        clone = copy.deepcopy(by_name[GROUP + suffix])
        clone.set("FullName", GROUP + "VRDriver" + suffix)
        for ref in clone.findall("StateRef"):
            clone.remove(ref)
        clone.insert(0, ET.Element("StateRef", Path=mapping[STATE + "Passenger"]))
        for connection in clone.iter("Connection"):
            target = connection.get("Target")
            if target == STATE + "ExitingVehicle":
                connection.set("Target", mapping[STATE + "PassengerExitHolster"])
            if target == STATE + "ChangeSeat":
                connection.set("Target", mapping[STATE + "PassengerChangeSeatHolster"])
        root.append(clone)
    handheld = ET.SubElement(root, "Group", FullName=GROUP + "VRDriverHandheld", Type="BaseGroup")
    for name in names[:-3]:
        ET.SubElement(handheld, "StateRef", Path=name)
    release = ET.SubElement(handheld, "Sink", Name="VR return sidearm", Start="0", End="100")
    ET.SubElement(release, "Connection", Target=STATE + "VRDriverHolster", Signal="vr_driver_holster")
    draw = ET.SubElement(by_name[STATE + "Driving"], "Sink", Name="VR draw sidearm", Start="0", End="100")
    ET.SubElement(draw, "Connection", Target=mapping[STATE + "PassengerDrawWeapon"], Signal="vr_driver_draw")
    root.extend(new)
    ET.indent(root, space="\t")
    data = ET.tostring(root, encoding="utf-8").replace(b"\n", b"\r\n")
    require(fingerprint(data) == DRIVER_GRAPH, "Driver graph differs from the reviewed state machine")
    return data


def write_recipe(raw, graph, output):
    # Describe the XML change as ranges in the user's original graph plus short
    # literal strings. The launcher can regenerate it without an XML dependency.
    positions = defaultdict(list)
    for start in range(len(raw) - 7):
        positions[raw[start:start + 8]].append(start)
    operations, literals, pos = [], bytearray(), 0
    while pos < len(graph):
        length, source = 0, 0
        for candidate in positions[graph[pos:pos + 8]]:
            if raw[candidate + length:candidate + length + 1] != graph[pos + length:pos + length + 1]:
                continue
            lo, hi = 8, min(len(raw) - candidate, len(graph) - pos)
            while lo < hi:
                mid = (lo + hi + 1) // 2
                if raw[candidate:candidate + mid] == graph[pos:pos + mid]:
                    lo = mid
                else:
                    hi = mid - 1
            if lo > length:
                length, source = lo, candidate
        if length:
            operations.append((source, length))
            pos += length
        else:
            if operations and operations[-1][0] < 0:
                last, count = operations[-1]
                operations[-1] = (last, count + 1)
            else:
                operations.append((-1 - len(literals), 1))
            literals.append(graph[pos])
            pos += 1
    require(all(32 <= b <= 126 and b not in (34, 92) for b in literals), "Unexpected literal character")
    text = ['// Generated by tools/prepare_driver_graph.py --recipe from the reviewed XML transformation.',
            'constexpr char literals[] =']
    text.extend('    "' + literals[i:i+80].decode('ascii') + '"' for i in range(0, len(literals), 80))
    text[-1] += ';'
    text.append('constexpr Range ranges[] = {')
    for i in range(0, len(operations), 5):
        text.append('    ' + ' '.join('{%d, %d},' % pair for pair in operations[i:i+5]))
    text.append('};')
    output.write_bytes(('\n'.join(text) + '\n').encode('ascii'))


def prepare(graph_file, retail, output):
    graph = driver_graph(graph_file.read_bytes())
    fat = (retail / "patch.fat").read_bytes()
    dat = (retail / "patch.dat").read_bytes()
    supported = {
        (STOCK_INDEX, STOCK_DATA),
        ("d6f16b38ce7aa80b3c232f9b2df3d32d0a2adaec05ea6d8904c818afd5a08402",
         "7b05bf8460ee8191da0e07a3dbf2b9192e74b9e565ca6e584893496a6f827508"),
    }
    require((fingerprint(fat), fingerprint(dat)) in supported, "Unsupported patch archive")
    item = struct.Struct("<4I")
    magic, version, flags, count = item.unpack_from(fat)
    rows = list(item.iter_unpack(fat[16:16 + count * 16]))
    require([r[0] for r in rows] == sorted(r[0] for r in rows) and GRAPH_ID not in {r[0] for r in rows},
            "Unexpected retail archive directory")
    start = (len(dat) + 3) & ~3
    # A nonzero unpacked-size field sends the retail reader through a decoder,
    # even when the low codec bits are zero. This XML is stored verbatim.
    rows.append((GRAPH_ID, 0, len(graph), start // 4))
    merged = item.pack(magic, version, flags, len(rows)) + b"".join(item.pack(*r) for r in sorted(rows))
    merged += fat[16 + count * 16:]
    payload = dat.ljust(start, b"\0") + graph
    output.mkdir(parents=True, exist_ok=False)
    (output / "patch.dat").write_bytes(payload)
    (output / "patch.fat").write_bytes(merged)
    print(f"patch.dat {len(payload)} {fingerprint(payload)}")
    print(f"patch.fat {len(merged)} {fingerprint(merged)}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("graph", type=Path, help="vehicles.gosm.xml extracted from the retail worlds archive")
    parser.add_argument("retail", type=Path, help="source Data_Win32 directory")
    parser.add_argument("output", type=Path, help="new staging directory")
    parser.add_argument("--recipe", type=Path, help="also regenerate the launcher XML transformation table")
    args = parser.parse_args()
    prepare(args.graph, args.retail, args.output)
    if args.recipe:
        raw=args.graph.read_bytes()
        write_recipe(raw, driver_graph(raw), args.recipe)
