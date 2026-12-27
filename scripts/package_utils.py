"""Use the CMake install step to remove the build tree's library search path."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


def install_programs(root, folder, *, desktop=False):
    deps = root / ".local/deps/usr"
    cmake = deps / "bin/cmake"
    env = os.environ.copy()
    if cmake.is_file():
        env["LD_LIBRARY_PATH"] = os.pathsep.join(filter(None, (
            str(deps / "lib/x86_64-linux-gnu"), env.get("LD_LIBRARY_PATH")
        )))
    else:
        cmake = "cmake"
    programs = {"reach-server": "reachterminal"}
    if desktop:
        programs["reach-desktop"] = "reachterminal-desktop"
    with tempfile.TemporaryDirectory() as tmp:
        for component, binary in programs.items():
            subprocess.run([cmake, "--install", root / "build", "--prefix", tmp,
                            "--component", component], check=True, env=env)
            program = Path(tmp) / binary
            if not program.is_file():
                raise SystemExit(f"Reconfigure and build the {binary} target before packaging")
            if os.fsencode(root.resolve()) in program.read_bytes():
                raise SystemExit(f"{binary} still contains a local build path. Use a Release build.")
            shutil.copy2(program, folder / binary)
