"""Build the Win32 OpenXR loader bundled with Far Cry 2 VR from the upstream SDK."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
import zipfile


SDK_REVISION = "75c53b6e853dc12c7b3c771edc9c9c841b15faaa"  # release-1.1.53


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sdk", type=Path, help="Local KhronosGroup/OpenXR-SDK checkout with release-1.1.53")
    parser.add_argument("output", type=Path, help="Destination openxr_loader.dll")
    args = parser.parse_args()
    patch = Path(__file__).with_name("openxr-implicit-layers.patch").resolve()
    with tempfile.TemporaryDirectory(prefix="fc2-openxr-") as temporary:
        root = Path(temporary)
        source, build = root / "sdk", root / "build"
        archive = root / "sdk.zip"
        subprocess.run(["git", "-C", args.sdk, "archive", "--format=zip", "-o", archive, SDK_REVISION], check=True)
        with zipfile.ZipFile(archive) as zipped:
            zipped.extractall(source)
        subprocess.run(["git", "apply", "--no-index", patch], cwd=source, check=True)
        subprocess.run(["cmake", "-S", source, "-B", build, "-A", "Win32",
                        "-DDYNAMIC_LOADER=ON", "-DBUILD_LOADER=ON",
                        "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded"], check=True)
        subprocess.run(["cmake", "--build", build, "--config", "Release", "--target", "openxr_loader",
                        "--parallel", "4"], check=True)
        dll = build / "src" / "loader" / "Release" / "openxr_loader.dll"
        args.output.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(dll, args.output)


if __name__ == "__main__":
    main()
