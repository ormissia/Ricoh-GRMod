#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build the GR IV HDF 1.21 capture-time film-edge renderer."""

import argparse
import base64
import hashlib
import json
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = HERE.parents[3] / "core/src/fw/gr4v121/aspect/filmedge-code.ts"
FREETYPE = "freetype-2.15.0"
FREETYPE_URL = f"https://downloads.sourceforge.net/project/freetype/freetype2/2.15.0/{FREETYPE}.tar.xz"
FREETYPE_SHA = "93cd47eb719c325107f2d3cf087d06299e944c3b48a40b55537302304dea1dd5"


def freetype_sources(output, cache):
    archive = cache / "ft.tar.xz"
    if archive.exists():
        data = archive.read_bytes()
    else:
        with urllib.request.urlopen(FREETYPE_URL, timeout=90) as stream:
            data = stream.read()
    if hashlib.sha256(data).hexdigest() != FREETYPE_SHA:
        raise ValueError(f"unexpected source digest for {FREETYPE}")
    if not archive.exists():
        cache.mkdir(parents=True, exist_ok=True)
        archive.write_bytes(data)
    source = output / FREETYPE
    if not source.exists():
        with tarfile.open(archive) as package:
            package.extractall(output, filter="data")
    return source


def run(*args):
    subprocess.run([str(arg) for arg in args], check=True)


def arm_compiler(zig):
    return [zig, "cc", "-target", "arm-linux-musleabi", "-mcpu=cortex_a9", "-marm", "-mfloat-abi=soft"]


def render_flags(ft):
    geometry = json.loads(OUT.with_name("filmedge-gates.json").read_text())
    lines = [f"enum {{ GATE_SCALE = {geometry['scale']} }};"]
    for name in ("eared", "shouldered"):
        points = ", ".join(f"{{{x}, {y}}}" for x, y in geometry[name])
        lines.append(f"static const GatePoint {name}[] = {{{points}}};")
    (ft.parent / "film_gate_geometry.inc").write_text("\n".join(lines) + "\n")
    return [
        "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-ffunction-sections", "-fdata-sections",
        "-I", HERE, "-I", ft.parent, "-I", ft / "include", "-I", ft / "src/smooth",
        "-DFT2_BUILD_LIBRARY", '-DFT_CONFIG_OPTIONS_H="ft-options.h"',
    ]


def render_sources(ft):
    return [
        HERE.parent / "film135.c", HERE / "frame422.c", HERE / "vector_page.c", HERE / "raster.c",
        *(ft / "src/base" / name for name in ("ftoutln.c", "ftutil.c", "ftdebug.c")),
    ]


def linked_image(cc, objects, directory, origin):
    from elftools.elf.elffile import ELFFile

    linker = directory / f"film135_{origin:x}.ld"
    linker.write_text(f"IMAGE_BASE = {origin:#x};\n" + (HERE / "asset.ld").read_text())
    elf = linker.with_suffix(".elf")
    run(
        *cc,
        "-O2",
        "-static",
        "-nostartfiles",
        "-Wl,-e,gr135_writer",
        "-Wl,--gc-sections",
        "-Wl,-T," + str(linker),
        *objects,
        "-lm",
        "-lc",
        "-o",
        elf,
    )
    with elf.open("rb") as file:
        e = ELFFile(file)
        loaded = [s for s in e.iter_sections() if s["sh_flags"] & 2 and s["sh_size"]]
        if [s.name for s in loaded] != [".text"] or loaded[0]["sh_flags"] & 1:
            raise ValueError(
                f"{elf}: unexpected sections {[(s.name, s['sh_flags']) for s in loaded]}"
            )
        if loaded[0]["sh_addr"] != origin or e.header["e_entry"] != origin:
            raise ValueError(f"{elf}: incorrect entry point")
        undefined = [
            s.name
            for s in e.get_section_by_name(".symtab").iter_symbols()
            if s.name and s["st_shndx"] == "SHN_UNDEF"
        ]
        if undefined:
            raise ValueError(f"{elf}: undefined symbols {undefined}")
        return loaded[0].data()


def build_asset(output, ft, zig, out):
    from gr_border_assets import write_art

    if subprocess.check_output([zig, "version"], text=True).strip() != "0.15.2":
        raise ValueError("The release image uses Zig 0.15.2")
    cc = arm_compiler(zig)
    flags = [
        *render_flags(ft), "-O2", "-g0", "-fno-stack-protector", "-fno-unwind-tables",
        "-fno-asynchronous-unwind-tables", "-fno-pic", "-fno-pie", "-fropi", "-frwpi",
        "-fno-jump-tables", "-fvisibility=hidden",
    ]
    directory = output / "asset"
    directory.mkdir(exist_ok=True)
    write_art(output)
    flags.extend(["-I", output])
    capture = ("capture_encoder.c", "capture_owner.c", "capture_input.c", "capture_stock.c",
               "review_screen.c", "review_first.c", "pending_review.c", "pending_playback.c", "gr_border.c", "live_preview.c")
    objects = []
    for src in [*(HERE / name for name in capture), *render_sources(ft)]:
        obj = directory / (src.stem + ".o")
        run(*cc, *flags, "-c", src, "-o", obj)
        objects.append(obj)
    image = linked_image(cc, objects, directory, 0x10000)
    if image != linked_image(cc, objects, directory, 0x54430000):
        raise ValueError("The ARM image changed at the second link address")
    image += bytes(-len(image) % 4)
    digest = hashlib.sha256(image).hexdigest()
    out.write_text(
        "// SPDX-License-Identifier: GPL-2.0-only\n"
        "// Generated by tools/gr4v121/filmedge/camera/build_asset.py.\n\n"
        f"// SHA-256 {digest}\n"
        f"export const FILMEDGE_CODE = '{base64.b64encode(image).decode()}';\n"
        f"export const FILMEDGE_CODE_LENGTH = {len(image)};\n"
    )
    print(f"FILMEDGE_CODE {len(image)} bytes  {digest}")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("output", type=Path, help="build and dependency directory")
    cli.add_argument("--zig", default="zig", help="Zig 0.15.2 executable")
    cli.add_argument("--archives", type=Path, help="cache for the verified FreeType source archive")
    cli.add_argument("--ts", type=Path, default=OUT, help="destination TypeScript module")
    cli.add_argument("--check-pages", nargs="+", type=Path, help="also run the host frame check on these GFE1 pages")
    cli.add_argument("--gr-previews", action="store_true", help="regenerate the GR camera and App previews with the host renderer")
    args = cli.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    ft = freetype_sources(output, args.archives or output / "archives")
    build_asset(output, ft, args.zig, args.ts)
    gc = "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections"
    if args.gr_previews:
        from gr_border_assets import build_previews

        sample = output / "render_gr_sample"
        run("cc", *render_flags(ft), "-I", output, "-O2", gc,
            HERE / "render_gr_sample.c", HERE / "gr_border.c", HERE / "frame422.c", "-o", sample)
        build_previews(sample)
    if args.check_pages:
        check = output / "check_frame_pages"
        run("cc", *render_flags(ft), "-O2", gc, HERE / "check_frame_pages.c", *render_sources(ft), "-lm", "-o", check)
        run(check, *args.check_pages)
