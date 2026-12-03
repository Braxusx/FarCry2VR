"""Compare two Win32 loaders using openxr_instance.cpp and both builds of openxr_layer.cpp."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("probe", "old_loader", "new_loader", "runtime", "layer32", "layer64"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="fc2-layers-") as tmp:
        folder = Path(tmp)

        def manifest(name, dll):
            file = folder / (name + ".json")
            layer = dict(name=name, library_path=str(dll.resolve()), api_version="1.0",
                         implementation_version="1", description="FC2VR test",
                         disable_environment="DISABLE_" + name)
            file.write_text(json.dumps(dict(file_format_version="1.0.0", api_layer=layer)), encoding="utf-8")
            return file

        bad = manifest("XR_APILAYER_FC2VR_64_only", args.layer64)
        good = manifest("XR_APILAYER_FC2VR_working", args.layer32)
        absent = manifest("XR_APILAYER_FC2VR_missing", folder / "missing.dll")

        def check(label, loader, layers, expected, healthy=False, explicit="-", override=None, runtime=None):
            env = os.environ.copy()
            for key in ("XR_ENABLE_API_LAYERS", "XR_API_LAYER_PATH", "XR_LOADER_DEBUG"):
                env.pop(key, None)
            env.update(override or {})
            result = subprocess.run([args.probe, loader, runtime or args.runtime, explicit, *layers],
                                    env=env, capture_output=True, text=True, check=True, timeout=30)
            output = result.stdout
            assert f"result={expected} healthy={int(healthy)}" in output, (label, output, result.stderr)
            if bad in layers:
                assert bad.stem + " (64-bit only)" in output, output
            print(label, output.splitlines()[-1], flush=True)

        check("Stock loader baseline", args.old_loader, [], 0)
        check("Stock loader with 64-bit-only layer", args.old_loader, [bad], -32)
        check("Updated loader baseline", args.new_loader, [], 0)
        check("64-bit-only layer", args.new_loader, [bad], 0)
        check("Missing optional DLL", args.new_loader, [absent], 0)
        check("Working 32-bit layer", args.new_loader, [good], 0, True)
        check("Both layers", args.new_loader, [bad, good], 0, True)
        check("Player disabled a working layer", args.new_loader, [good], 0, override={"DISABLE_" + good.stem: "1"})
        check("Explicit incompatible layer", args.new_loader, [bad, good], -32, explicit=bad.stem)
        check("Explicit layer via environment", args.new_loader, [good, bad], -32, override={"XR_ENABLE_API_LAYERS": bad.stem})
        check("Genuine runtime failure", args.new_loader, [], -51, runtime=folder / "missing-runtime.json")


if __name__ == "__main__":
    main()
