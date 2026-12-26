"""Test private copies of two retail installations. The retail directories are read-only inputs."""
import argparse
import configparser
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile


def run_game_op(exe, root, operation, env):
    report = root.parent / (root.name + "-result.txt")
    report.unlink(missing_ok=True)
    process = subprocess.run([exe, "--op", operation, "--game", root, "--result", report],
                             env=env, timeout=120)
    text = report.read_text(encoding="utf-8") if report.is_file() else "No result file"
    assert process.returncode == 0 and text.startswith("ok=1"), (process.returncode, text)
    return text


def ini_settings(raw):
    config = configparser.ConfigParser(interpolation=None, strict=False)
    config.read_string(raw.decode("utf-8-sig"))
    return {(section, key): value for section in config.sections() for key, value in config[section].items()}


def copy_archive(retail, fixture, stem, wanted):
    src, dst = retail / "Data_Win32" / stem, fixture / "Data_Win32" / stem
    dst.parent.mkdir(parents=True, exist_ok=True)
    data = src.with_suffix(".fat").read_bytes()
    magic, version, flags, count = struct.unpack_from("<4I", data)
    assert magic == 0x46415432 and version == 5
    index = []
    with src.with_suffix(".dat").open("rb") as source, dst.with_suffix(".dat").open("wb") as target:
        for key, meta, size, where in struct.iter_unpack("<4I", data[16:16 + 16 * count]):
            if key not in wanted:
                continue
            packed = size & 0x3fffffff
            length = packed if meta & 3 else (meta >> 2 or packed)
            source.seek((where << 2) | (size >> 30))
            target.write(bytes((-target.tell()) % 4))
            index.append((key, meta, packed, target.tell() >> 2))
            chunk = source.read(length)
            assert len(chunk) == length
            target.write(chunk)
    dst.with_suffix(".fat").write_bytes(struct.pack("<4I", magic, version, flags, len(index)) +
                                        b"".join(struct.pack("<4I", *row) for row in index))


def check_driver_graph(launcher, previous, retail, game, env):
    # Exercise the actual launcher against a private copy of the complete retail
    # patch. Its worlds archive in this fixture already contains the source XML.
    data = game / "Data_Win32"
    dat, fat = data / "patch.dat", data / "patch.fat"
    for file in (dat, fat):
        shutil.copyfile(retail / "Data_Win32" / file.name, file)
    stock_dat, stock_fat = dat.read_bytes(), fat.read_bytes()
    ini = game / "bin/fc2vr.ini"
    assert not ini.exists()
    run_game_op(launcher, game, "install", env)
    assert ini_settings(ini.read_bytes())["VR", "driversidearm"] == "0"
    installed = fat.read_bytes()
    assert hashlib.sha256(installed).hexdigest() in {
        "a881b8fc25a8e81495add46e14f7c966fa3781eae88c85a4a6f92142618cd708",
        "eb43a4e4bebec1253d6b0b74926b95dc1d906205f108217d292e7f8256e44a59",
    }
    count = struct.unpack_from("<I", installed, 12)[0]
    rows = list(struct.iter_unpack("<4I", installed[16:16 + count * 16]))
    index, = [i for i, row in enumerate(rows) if row[0] == 0xa95221c9]
    _, meta, size, where = rows[index]
    # The retail file reader tests the complete unpacked-size field before
    # dispatching a decoder. Plain XML requires the raw stream path.
    assert meta == 0 and size == 120045
    with dat.open("rb") as stream:
        stream.seek(where << 2)
        assert stream.read(size).startswith(b"<BlackBox.GOStateMachine ")
    # GOG has an older broken index. On Steam, interrupt after writing the DAT.
    recovery = bytearray(stock_fat)
    if len(stock_fat) == 3460:
        recovery = bytearray(installed)
        struct.pack_into("<I", recovery, 16 + index * 16 + 4, size << 2)
        assert hashlib.sha256(recovery).hexdigest() == "805dc59d86416f41b6756552d37a10be757e2e299c2f806b552f7239ba0f267f"
    enabled = ini.read_bytes().replace(b"DriverSidearm=0", b"DriverSidearm=1")
    assert ini_settings(enabled)["VR", "driversidearm"] == "1"
    ini.write_bytes(enabled)
    fat.write_bytes(recovery)
    run_game_op(launcher, game, "install", env)
    assert fat.read_bytes() == installed and ini.read_bytes() == enabled
    fat.write_bytes(recovery)
    run_game_op(launcher, game, "uninstall", env)
    assert fat.read_bytes() == stock_fat and dat.read_bytes() == stock_dat
    assert ini.read_bytes() == enabled
    ini.unlink()  # Start from settings actually shipped by the previous release.
    run_game_op(previous, game, "install", env)
    assert fat.read_bytes() == stock_fat
    prior = ini.read_bytes() + b"\r\n[Holds]\r\nCalibrationTest=kept\r\n"
    ini.write_bytes(prior)
    assert ("VR", "driversidearm") not in ini_settings(prior)
    report = run_game_op(launcher, game, "install", env)
    assert fat.read_bytes() == installed, report
    upgraded = ini.read_bytes()
    settings = ini_settings(upgraded)
    assert settings["VR", "driversidearm"] == "0"
    assert ini_settings(prior).items() <= settings.items()
    run_game_op(launcher, game, "uninstall", env)
    assert fat.read_bytes() == stock_fat and dat.read_bytes() == stock_dat
    # A loose mod may override the same path even with byte-exact retail archives.
    override = data / "scripts/engine/objects/pawn/statemachine/vehicles.gosm.xml"
    override.parent.mkdir(parents=True)
    override.write_bytes(b"custom vehicle behavior")
    report = run_game_op(launcher, game, "install", env)
    assert "Driver sidearm unavailable" in report
    run_game_op(launcher, game, "uninstall", env)
    assert override.read_bytes() == b"custom vehicle behavior"
    assert fat.read_bytes() == stock_fat and dat.read_bytes() == stock_dat
    assert not (game / "bin/fc2vr_driver_patch").exists()
    override.unlink()
    # Original patch files can be paired with a custom worlds archive.
    copy_archive(retail, game, "worlds/worlds", set())
    report = run_game_op(launcher, game, "install", env)
    assert "Driver sidearm unavailable" in report and not (game / "bin/fc2vr_driver_patch").exists()
    assert fat.read_bytes() == stock_fat and dat.read_bytes() == stock_dat
    run_game_op(launcher, game, "uninstall", env)
    assert ini.read_bytes() == upgraded
    ini.unlink()  # The next fixture upgrades a fresh copy of the previous release.


def variants(path, name, probe):
    data = bytearray(path.read_bytes())
    pe = struct.unpack_from("<I", data, 60)[0]
    section_table = pe + 24 + struct.unpack_from("<H", data, pe + 20)[0]
    sections = [struct.unpack_from("<8s4I", data, section_table + 40 * i)
                for i in range(struct.unpack_from("<H", data, pe + 6)[0])]

    def raw(rva):
        return next(start + rva - va for _, _, va, size, start in sections if va <= rva < va + size)

    def check(expected):
        path.write_bytes(data)
        subprocess.run([probe, path, expected], check=True, timeout=20)

    check(name)
    struct.pack_into("<I", data, pe + 8, 0x65432101)
    size = struct.unpack_from("<I", data, pe + 24 + 56)[0]
    struct.pack_into("<I", data, pe + 24 + 56, size + 0x1000)
    data.extend(b"Compatibility fixture overlay")
    check(name)
    # Simulate an add-on redirecting a known function. The other interfaces
    # still identify the layout; mismatching hook sites keep their own checks.
    first, second = (0x9e460, 0x51d5e0) if name == "steam" else (0x9d640, 0x50f650)
    data[raw(first)] ^= 1
    check(name)
    data[raw(second)] ^= 1
    check("unknown")
    data[raw(second)] ^= 1
    path.write_bytes(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("launcher", "previous", "probe", "gog", "steam"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    catalog = (Path(__file__).resolve().parents[2] / "launcher/src/assets/catalog.cpp").read_text()
    assets = dict(re.findall(r'\{"(fc2vr_[^"]+\.(?:bin|wav))",\s*\d+,\s*"([a-f0-9]{64})"', catalog))
    source_ids = {int(i, 16) for i in re.findall(r'\{"[^"]+", (0x[0-9a-f]+)u,', catalog)}
    assert len(assets) == 22 and "fc2vr_nitro_start.wav" in assets and source_ids
    sound = 0xb83d7f2f
    assert sound in source_ids
    with tempfile.TemporaryDirectory(prefix="fc2-compat-") as tmp:
        root = Path(tmp)
        env = os.environ.copy()
        profile = root / "profile"
        for key, sub in {"USERPROFILE": "", "LOCALAPPDATA": "AppData/Local", "APPDATA": "AppData/Roaming"}.items():
            (profile / sub).mkdir(parents=True, exist_ok=True)
            env[key] = str(profile / sub)
        env.update(HOMEDRIVE=profile.drive, HOMEPATH=str(profile)[2:])
        for edition, retail in (("gog", args.gog), ("steam", args.steam)):
            game = root / ("Édition " + edition)
            binary = game / "bin"
            binary.mkdir(parents=True)
            for file in ("FarCry2.exe", "Dunia.dll"):
                shutil.copyfile(retail / "bin" / file, binary / file)
            variants(binary / "Dunia.dll", edition, args.probe)
            stems = ("patch", "worlds/worlds", "common")
            dlc = "downloadcontent/dlc1/entitylibrary"
            has_dlc = (retail / "Data_Win32" / (dlc + ".fat")).is_file()
            clip = "downloadcontent/dlc1/dlc1"
            has_clip = (retail / "Data_Win32" / (clip + ".fat")).is_file()
            unavailable = set()
            if has_dlc:
                stems += (dlc,)
            else:
                unavailable.update(("fc2vr_crossbow_bolt.bin", "fc2vr_crossbow_shaft.bin"))
            if has_clip:
                stems += (clip,)
            if not (has_clip and has_dlc):
                unavailable.add("fc2vr_native_crossbow_grip.bin")
            for stem in stems:
                copy_archive(retail, game, stem, source_ids)
            check_driver_graph(args.launcher, args.previous, retail, game, env)
            copy_archive(retail, game, "worlds/worlds", source_ids)
            copy_archive(retail, game, "patch", source_ids)
            run_game_op(args.previous, game, "install", env)
            ini = binary / "fc2vr.ini"
            settings = ini.read_bytes() + b"\r\n[CompatibilityTest]\r\nUserSetting=kept\r\n"
            ini.write_bytes(settings)
            defaults = ini_settings((Path(__file__).resolve().parents[2] / "launcher/payload/fc2vr.ini").read_bytes())
            expected_upgrade = {**defaults, **ini_settings(settings)}
            custom_patch = [(game / "Data_Win32" / name).read_bytes() for name in ("patch.fat", "patch.dat")]
            for attempt in range(2):
                report = run_game_op(args.launcher, game, "install", env)
                assert "Driver sidearm unavailable" in report
                assert custom_patch == [(game / "Data_Win32" / name).read_bytes() for name in ("patch.fat", "patch.dat")]
                for file, digest in assets.items():
                    if file in unavailable:
                        assert not (binary / file).exists()
                        continue
                    assert hashlib.sha256((binary / file).read_bytes()).hexdigest() == digest, file
                if attempt == 0:
                    settings = ini.read_bytes()
                    assert ini_settings(settings) == expected_upgrade
                else:
                    assert ini.read_bytes() == settings
            run_game_op(args.launcher, game, "uninstall", env)
            assert ini.read_bytes() == settings
            for stem in stems:
                copy_archive(retail, game, stem, source_ids - {sound})
            custom = binary / "fc2vr_mag_insert.wav"
            custom.write_bytes(b"player's custom sound")
            run_game_op(args.launcher, game, "install", env)
            assert custom.read_bytes() == b"player's custom sound"
            receipt = (binary / "fc2vr_install.txt").read_text()
            assert "optional-skipped=fc2vr_mag_insert.wav" in receipt
            for file, digest in assets.items():
                if file in unavailable:
                    assert not (binary / file).exists()
                elif file.endswith(".bin"):
                    assert hashlib.sha256((binary / file).read_bytes()).hexdigest() == digest
            run_game_op(args.launcher, game, "uninstall", env)
            assert custom.read_bytes() == b"player's custom sound"
            for stem in stems:
                (game / "Data_Win32" / stem).with_suffix(".fat").unlink()
            run_game_op(args.launcher, game, "install", env)
            assert (binary / "dinput8.dll").exists() and (binary / "openxr_loader.dll").exists()
            assert (binary / "fc2vr_install.txt").read_text().count("optional-skipped=") == len(assets)
            run_game_op(args.launcher, game, "uninstall", env)
            assert custom.read_bytes() == b"player's custom sound" and ini.read_bytes() == settings
            isolated = root / ("readonly-profile-" + edition)
            local = isolated / "AppData/Local"
            (local / "FarCry2VR").mkdir(parents=True)
            (local / "FarCry2VR/profiles").write_bytes(b"unavailable")
            blocked_env = dict(env, USERPROFILE=str(isolated), HOMEDRIVE=isolated.drive,
                               HOMEPATH=str(isolated)[2:], LOCALAPPDATA=str(local),
                               APPDATA=str(isolated / "AppData/Roaming"))
            vr_exe = binary / "FarCry2VR.exe"
            vr_exe.mkdir()
            report = run_game_op(args.launcher, game, "install", blocked_env)
            assert "session only" in report and "launch-exe=original" in (binary / "fc2vr_install.txt").read_text()
            vr_exe.rmdir()
            vr_exe.write_bytes(b"existing launcher from another tool")
            run_game_op(args.launcher, game, "uninstall", blocked_env)
            assert vr_exe.read_bytes() == b"existing launcher from another tool"
            assert not (local / "FarCry2VR/launcher.ini").exists()
            print(edition, "modified layouts, upgrade, reinstall, optional assets, custom files, original EXE and session-only preferences passed", flush=True)


if __name__ == "__main__":
    main()
