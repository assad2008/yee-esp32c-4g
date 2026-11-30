"""Compile or syntax-check product C files with the local Arduino ESP-IDF 5.5.4 SDK."""
import argparse
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--sdk", type=Path, required=True)
parser.add_argument("--gcc", type=Path, required=True, help="RISC-V GCC path (also locates target headers)")
parser.add_argument("--clang-tidy", type=Path, help="Check the same translation units without starting GCC")
args = parser.parse_args()
sdk, gcc = args.sdk.resolve(), args.gcc.resolve()
config = sdk / "dio_qspi" / "include"
if not gcc.is_file() or not (config / "sdkconfig.h").is_file():
    parser.error("Expected ESP32-C3 compiler and matching dio_qspi SDK")
components = root / "firmware/components"
sources = sorted(components.glob("*/*.c")) + [root / "firmware/main/app_main.c"]
include_dirs = sorted(components.glob("*/include"))
flags = [f"-I{p.as_posix()}" for p in include_dirs] + [f"-I{config.as_posix()}"]
with tempfile.TemporaryDirectory(prefix="4gwifi-sdk-") as work:
    if args.clang_tidy:
        toolchain = gcc.parent.parent
        builtins = next((toolchain / "lib/gcc/riscv32-esp-elf").glob("*/include"))
        includes = shlex.split((sdk / "flags/includes").read_text())
        flags += ["--target=riscv32-unknown-elf", "-march=rv32imc", "-std=gnu17",
                  "-Wno-unknown-attributes", "-Wno-ignored-attributes",
                  "-isystem", builtins.as_posix(), "-isystem", (toolchain/"riscv32-esp-elf/include").as_posix()]
        for i, flag in enumerate(includes):
            if flag == "-iwithprefixbefore":
                flags.append("-I" + (sdk / "include" / includes[i+1]).as_posix())
        flags += shlex.split((sdk/"flags/defines").read_text())
        import json
        database = [{"directory":str(root), "file":str(src),
                     "arguments":["clang", *flags, "-c", str(src)]} for src in sources]
        Path(work, "compile_commands.json").write_text(json.dumps(database), encoding="utf-8")
        subprocess.run([str(args.clang_tidy), "-p", work, "--checks=-*,clang-analyzer-core.DivideZero",
                        *map(str,sources)],check=True)
    else:
        flags += [f"@{sdk}/flags/c_flags", f"@{sdk}/flags/defines", "-iprefix",
                  (sdk / "include").as_posix()+"/", f"@{sdk}/flags/includes",
                  "-Os", "-Wall", "-Werror=implicit-function-declaration"]
        for index, src in enumerate(sources):
            subprocess.run([str(gcc), *flags, "-c", str(src), "-o", str(Path(work)/f"{index}.o")],check=True)
print(f"Checked {len(sources)} target C units. This does not link a firmware image.")
