#!/usr/bin/env python3
"""Build the native N64 RDP shader headers from the GLSL sources.

Compiles the shaders with glslangValidator, optimizes with spirv-opt and
validates with spirv-val (all targeting Vulkan 1.1), then writes the SPIR-V
modules and the resource-layout offsets into the committed headers:

  rasterizer_native.hpp        rasterizer.comp (SMALL_TYPES=1, DEBUG_ENABLE=0)
  depth_blend_native.hpp       depth_blend.comp (DEBUG_ENABLE=0), all four
                               SUBGROUP x SMALL_TYPES variants
  upscaled_domain_native.hpp   extract_vram.comp, update_upscaled_domain_pre.comp
                               and update_upscaled_domain_resolve.comp (SMALL_TYPES=0)
  tmem_update_native.hpp       tmem_update.comp (DEBUG_ENABLE=0)

The resource-layout offsets refer to slangmosh.hpp's reflection_bank, which is
unchanged because these shaders keep the same descriptor bindings and
specialization constants as their bank counterparts.

    python3 tools/parallel-rdp/build_native_shaders.py            write the headers
    python3 tools/parallel-rdp/build_native_shaders.py --check    verify byte-for-byte

Python 3 standard library only. Generation is deterministic.
"""

import argparse
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHADERS = ROOT / "ares" / "n64" / "vulkan" / "parallel-rdp" / "parallel-rdp" / "shaders"

LAYOUT_SIZE = 348
TMEM_UPDATE_LAYOUT_OFFSET = 0

# reflection_bank offsets in slangmosh.hpp (same bindings/spec constants).
RASTERIZER_LAYOUT_OFFSET = 6960
DEPTH_BLEND_LAYOUT_OFFSETS = {
    (0, 0): 5220,
    (1, 0): 5568,
    (0, 1): 5916,
    (1, 1): 6264,
}
EXTRACT_VRAM_LAYOUT_OFFSET = 9744
UPDATE_UPSCALED_DOMAIN_PRE_LAYOUT_OFFSET = 11136
UPDATE_UPSCALED_DOMAIN_RESOLVE_LAYOUT_OFFSET = 11484


def require_tool(name):
    path = shutil.which(name)
    if not path:
        raise SystemExit(f"build_native_shaders.py: {name} not found on PATH")
    return path


def count_op_undef(words):
    """Count OpUndef instructions in a SPIR-V binary instruction stream."""
    count = 0
    i = 5
    while i < len(words):
        op = words[i] & 0xFFFF
        wc = words[i] >> 16
        if wc == 0 or i + wc > len(words):
            raise ValueError(f"invalid SPIR-V instruction at word {i}")
        if op == 1:
            count += 1
        i += wc
    return count


def compile_shader(glslang, spirv_opt, spirv_val, shader, defines, tempdir, tag):
    """Compile one shader into SPIR-V words, validated for Vulkan 1.1."""
    source = (SHADERS / shader).read_text()
    # glslang requires #extension GL_GOOGLE_include_directive before #include.
    lines = source.splitlines(keepends=True)
    with_include = []
    inserted = False
    for line in lines:
        with_include.append(line)
        if not inserted and line.strip() == "#version 450":
            with_include.append("#extension GL_GOOGLE_include_directive : require\n")
            inserted = True
    if not inserted:
        raise SystemExit(f"build_native_shaders.py: {shader} has no '#version 450'")

    work = tempdir / tag
    work.mkdir(parents=True, exist_ok=True)
    src = work / shader
    src.write_text("".join(with_include))
    compiled = work / (Path(shader).stem + ".spv")
    optimized = work / (Path(shader).stem + ".opt.spv")

    cmd = [
        glslang, "-V", "--target-env", "vulkan1.1", f"-I{SHADERS}",
        *[f"-D{name}={value}" for name, value in defines],
        "-o", str(compiled), str(src),
    ]
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        sys.stderr.write(result.stdout)
        sys.stderr.write(result.stderr)
        raise SystemExit(f"build_native_shaders.py: glslangValidator failed for {shader} ({tag})")

    cmd = [spirv_opt, "-O", "--target-env=vulkan1.1", str(compiled), "-o", str(optimized)]
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        sys.stderr.write(result.stdout)
        sys.stderr.write(result.stderr)
        raise SystemExit(f"build_native_shaders.py: spirv-opt failed for {shader} ({tag})")

    cmd = [spirv_val, "--target-env", "vulkan1.1", str(optimized)]
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        sys.stderr.write(result.stdout)
        sys.stderr.write(result.stderr)
        raise SystemExit(f"build_native_shaders.py: spirv-val failed for {shader} ({tag})")

    data = optimized.read_bytes()
    if len(data) % 4:
        raise SystemExit(f"build_native_shaders.py: {shader} ({tag}) produced a truncated module")
    return list(struct.unpack(f"<{len(data) // 4}I", data))


def format_array(name, words):
    lines = [f"static const uint32_t {name}[] =", "{"]
    for i in range(0, len(words), 8):
        lines.append("\t" + " ".join(f"0x{word:08x}u," for word in words[i:i + 8]))
    lines.append("};")
    return lines


def header_text(comment, constants, arrays):
    lines = list(comment)
    lines += ["#pragma once", "#include <stddef.h>", "#include <stdint.h>", "namespace RDP", "{"]
    lines += [f"static constexpr size_t {name} = {value};" for name, value in constants]
    for name, words in arrays:
        lines += format_array(name, words)
    lines += ["}", ""]
    return "\n".join(lines)


def build_outputs():
    glslang = require_tool("glslangValidator")
    spirv_opt = require_tool("spirv-opt")
    spirv_val = require_tool("spirv-val")

    outputs = {}
    with tempfile.TemporaryDirectory(prefix="phobos-native-shaders-") as tmp:
        tempdir = Path(tmp)

        raster_words = compile_shader(
            glslang, spirv_opt, spirv_val, "rasterizer.comp",
            [("SMALL_TYPES", 1), ("DEBUG_ENABLE", 0)], tempdir, "rasterizer")
        outputs[SHADERS / "rasterizer_native.hpp"] = header_text(
            [
                "// Generated by tools/parallel-rdp/build_native_shaders.py from shaders/rasterizer.comp",
                "// (SMALL_TYPES=1, DEBUG_ENABLE=0). Do not edit; run the script again after changing the shader.",
            ],
            [
                ("rasterizer_native_layout_offset", RASTERIZER_LAYOUT_OFFSET),
                ("rasterizer_native_layout_size", LAYOUT_SIZE),
            ],
            [("rasterizer_native_spirv", raster_words)])

        depth_constants = []
        depth_arrays = []
        for subgroup in (0, 1):
            for small_types in (0, 1):
                tag = f"subgroup{subgroup}_small{small_types}"
                words = compile_shader(
                    glslang, spirv_opt, spirv_val, "depth_blend.comp",
                    [("SUBGROUP", subgroup), ("SMALL_TYPES", small_types), ("DEBUG_ENABLE", 0)],
                    tempdir, f"depth_blend_{tag}")
                depth_constants.append(
                    (f"depth_blend_native_layout_offset_{tag}",
                     DEPTH_BLEND_LAYOUT_OFFSETS[(subgroup, small_types)]))
                depth_arrays.append((f"depth_blend_native_spirv_{tag}", words))
        depth_constants.append(("depth_blend_native_layout_size", LAYOUT_SIZE))
        outputs[SHADERS / "depth_blend_native.hpp"] = header_text(
            [
                "// Generated by tools/parallel-rdp/build_native_shaders.py from shaders/depth_blend.comp",
                "// (DEBUG_ENABLE=0) for SUBGROUP in {0,1} x SMALL_TYPES in {0,1}.",
                "// Do not edit; run the script again after changing the shader.",
            ],
            depth_constants, depth_arrays)

        extract_words = compile_shader(
            glslang, spirv_opt, spirv_val, "extract_vram.comp",
            [("SMALL_TYPES", 0)], tempdir, "extract_vram")
        pre_words = compile_shader(
            glslang, spirv_opt, spirv_val, "update_upscaled_domain_pre.comp",
            [("SMALL_TYPES", 0)], tempdir, "update_upscaled_domain_pre")
        resolve_words = compile_shader(
            glslang, spirv_opt, spirv_val, "update_upscaled_domain_resolve.comp",
            [("SMALL_TYPES", 0)], tempdir, "update_upscaled_domain_resolve")
        outputs[SHADERS / "upscaled_domain_native.hpp"] = header_text(
            [
                "// Generated by tools/parallel-rdp/build_native_shaders.py from shaders/extract_vram.comp,",
                "// shaders/update_upscaled_domain_pre.comp and shaders/update_upscaled_domain_resolve.comp",
                "// (SMALL_TYPES=0). Do not edit; run the script again after changing a shader.",
            ],
            [
                ("extract_vram_native_layout_offset", EXTRACT_VRAM_LAYOUT_OFFSET),
                ("update_upscaled_domain_pre_native_layout_offset", UPDATE_UPSCALED_DOMAIN_PRE_LAYOUT_OFFSET),
                ("update_upscaled_domain_resolve_native_layout_offset", UPDATE_UPSCALED_DOMAIN_RESOLVE_LAYOUT_OFFSET),
                ("upscaled_domain_native_layout_size", LAYOUT_SIZE),
            ],
            [
                ("extract_vram_native_spirv", extract_words),
                ("update_upscaled_domain_pre_native_spirv", pre_words),
                ("update_upscaled_domain_resolve_native_spirv", resolve_words),
            ])

        tmem_words = compile_shader(
            glslang, spirv_opt, spirv_val, "tmem_update.comp",
            [("DEBUG_ENABLE", 0)], tempdir, "tmem_update")
        tmem_undef_count = count_op_undef(tmem_words)
        if tmem_undef_count:
            raise RuntimeError(
                f"build_native_shaders.py: tmem_update.comp has {tmem_undef_count} OpUndef instructions")
        outputs[SHADERS / "tmem_update_native.hpp"] = header_text(
            [
                "// Generated by tools/parallel-rdp/build_native_shaders.py from shaders/tmem_update.comp",
                "// (DEBUG_ENABLE=0). Do not edit; run the script again after changing the shader.",
            ],
            [
                ("tmem_update_native_layout_offset", TMEM_UPDATE_LAYOUT_OFFSET),
                ("tmem_update_native_layout_size", LAYOUT_SIZE),
            ],
            [("tmem_update_native_spirv", tmem_words)])

    return outputs


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--check", action="store_true",
                        help="write nothing; exit 1 unless the headers are what the script generates")
    args = parser.parse_args()

    outputs = build_outputs()
    if args.check:
        mismatch = False
        for path, text in outputs.items():
            try:
                current = path.read_text()
            except FileNotFoundError:
                current = None
            if current != text:
                print(f"{path.relative_to(ROOT)} is out of date: run python3 -B tools/parallel-rdp/build_native_shaders.py")
                mismatch = True
            else:
                print(f"{path.relative_to(ROOT)}: matches")
        raise SystemExit(1 if mismatch else 0)

    for path, text in outputs.items():
        path.write_text(text)
        print(f"wrote {path.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
