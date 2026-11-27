#!/usr/bin/env python3
"""Fetch and texture-pack the 7 standalone CC-BY-4.0 console GLBs from Hakimba/cartouche."""

import hashlib
import io
import json
import os
import struct
import urllib.request
from pathlib import Path
from PIL import Image

CARTOUCHE_SHA = "6698c1314353d6d210e36b278a7344ad2ac665a2"
BASE_RAW = f"https://raw.githubusercontent.com/Hakimba/cartouche/{CARTOUCHE_SHA}/app/carousel/consoles"

CONSOLES = [
    "nes",
    "snes",
    "megadrive",
    "mastersystem",
    "gbc",
    "gba_sp",
    "psp",
]

MAX_TEX_DIM = 512
ROOT = Path(__file__).resolve().parents[2]
OUT_DIR = ROOT / "android/app/src/main/assets/carts/consoles"
SCRATCH_DIR = Path("/home/garyb/Mounts/Hot Stick/.phobos-scratch/cartouche-src")
MANIFEST_PATH = Path(__file__).resolve().parent / "MANIFEST.json"

MAGIC_GLTF = 0x46546C67
CHUNK_JSON = 0x4E4F534A
CHUNK_BIN = 0x004E4942


def fetch_bytes(url: str, cache_file: Path) -> bytes:
    if cache_file.is_file() and cache_file.stat().st_size > 0:
        return cache_file.read_bytes()
    cache_file.parent.mkdir(parents=True, exist_ok=True)
    req = urllib.request.Request(url, headers={"User-Agent": "Phobos-Asset-Importer/1.0"})
    with urllib.request.urlopen(req, timeout=30) as resp:
        data = resp.read()
    cache_file.write_bytes(data)
    return data


def downscale_png(png_bytes: bytes, max_dim: int = MAX_TEX_DIM) -> bytes:
    img = Image.open(io.BytesIO(png_bytes))
    if max(img.width, img.height) > max_dim:
        scale = max_dim / max(img.width, img.height)
        new_w = max(1, int(round(img.width * scale)))
        new_h = max(1, int(round(img.height * scale)))
        img = img.resize((new_w, new_h), Image.Resampling.LANCZOS)
    buf = io.BytesIO()
    img.save(buf, format="PNG", optimize=True)
    return buf.getvalue()


def parse_glb(data: bytes):
    magic, version, length = struct.unpack_from("<III", data, 0)
    if magic != MAGIC_GLTF or version != 2:
        raise ValueError(f"Invalid GLB header: magic={magic:#x}, version={version}")
    offset = 12
    gltf_json = None
    bin_chunk = b""
    while offset + 8 <= len(data):
        clen, ctype = struct.unpack_from("<II", data, offset)
        offset += 8
        chunk = data[offset : offset + clen]
        offset += clen
        if ctype == CHUNK_JSON:
            gltf_json = json.loads(chunk.decode("utf-8").rstrip("\x00 "))
        elif ctype == CHUNK_BIN:
            bin_chunk = chunk
    if gltf_json is None:
        raise ValueError("Missing JSON chunk")
    return gltf_json, bin_chunk


def build_glb(gltf_json: dict, bin_chunk: bytes) -> bytes:
    json_bytes = json.dumps(gltf_json, separators=(",", ":"), ensure_ascii=True).encode("utf-8")
    json_pad = (-len(json_bytes)) % 4
    json_bytes += b" " * json_pad
    bin_pad = (-len(bin_chunk)) % 4
    bin_padded = bin_chunk + (b"\x00" * bin_pad)
    total = 12 + 8 + len(json_bytes) + 8 + len(bin_padded)
    out = bytearray(total)
    struct.pack_into("<III", out, 0, MAGIC_GLTF, 2, total)
    pos = 12
    struct.pack_into("<II", out, pos, len(json_bytes), CHUNK_JSON)
    pos += 8
    out[pos : pos + len(json_bytes)] = json_bytes
    pos += len(json_bytes)
    struct.pack_into("<II", out, pos, len(bin_padded), CHUNK_BIN)
    pos += 8
    out[pos : pos + len(bin_padded)] = bin_padded
    return bytes(out)


def count_tris_and_bounds(gltf_json: dict):
    tris = 0
    pos_min = [float("inf")] * 3
    pos_max = [float("-inf")] * 3
    accessors = gltf_json.get("accessors", [])
    for m in gltf_json.get("meshes", []):
        for p in m.get("primitives", []):
            if "indices" in p:
                tris += accessors[p["indices"]]["count"] // 3
            pos_idx = p.get("attributes", {}).get("POSITION")
            if pos_idx is not None:
                acc = accessors[pos_idx]
                if "min" in acc and "max" in acc:
                    for i in range(3):
                        pos_min[i] = min(pos_min[i], acc["min"][i])
                        pos_max[i] = max(pos_max[i], acc["max"][i])
    return tris, pos_min, pos_max


def pack_console(cid: str) -> dict:
    src_glb = fetch_bytes(f"{BASE_RAW}/{cid}/{cid}.glb", SCRATCH_DIR / cid / f"{cid}.glb")
    license_txt = fetch_bytes(f"{BASE_RAW}/{cid}/LICENSE.txt", SCRATCH_DIR / cid / "LICENSE.txt").decode("utf-8", errors="replace")

    j, bin_data = parse_glb(src_glb)
    exts_req = j.get("extensionsRequired", [])
    if exts_req:
        raise ValueError(f"{cid}: unsupported extensionsRequired={exts_req}")

    images = j.get("images", [])
    buffer_views = j.setdefault("bufferViews", [])
    buffers = j.setdefault("buffers", [{"byteLength": len(bin_data)}])

    # Rebuild bin chunk cleanly: keep non-image buffer views intact, append downscaled PNGs at end,
    # or replace embedded image bytes in-place by appending new views (unused old embedded image bytes
    # are reclaimed if we rebuild, so let's compact non-image views if any image was embedded).
    old_image_bvs = {im["bufferView"] for im in images if "bufferView" in im}
    new_bin = bytearray()
    bv_remap = {}

    for idx, bv in enumerate(buffer_views):
        if idx in old_image_bvs:
            continue
        off = bv.get("byteOffset", 0)
        length = bv["byteLength"]
        pad = (-len(new_bin)) % 4
        new_bin.extend(b"\x00" * pad)
        new_off = len(new_bin)
        new_bin.extend(bin_data[off : off + length])
        new_bv = dict(bv)
        new_bv["buffer"] = 0
        new_bv["byteOffset"] = new_off
        bv_remap[idx] = new_bv

    # Remap accessors and sparse indices/values if any (none expected to reference image bvs)
    rebuilt_bvs = []
    old_to_new_bv = {}
    for idx, bv in enumerate(buffer_views):
        if idx in bv_remap:
            old_to_new_bv[idx] = len(rebuilt_bvs)
            rebuilt_bvs.append(bv_remap[idx])

    for acc in j.get("accessors", []):
        if "bufferView" in acc:
            acc["bufferView"] = old_to_new_bv[acc["bufferView"]]
        if "sparse" in acc:
            sp = acc["sparse"]
            if "indices" in sp and "bufferView" in sp["indices"]:
                sp["indices"]["bufferView"] = old_to_new_bv[sp["indices"]["bufferView"]]
            if "values" in sp and "bufferView" in sp["values"]:
                sp["values"]["bufferView"] = old_to_new_bv[sp["values"]["bufferView"]]

    tex_dims = []
    for im in images:
        if "uri" in im:
            uri = im.pop("uri")
            raw_png = fetch_bytes(f"{BASE_RAW}/{cid}/{uri}", SCRATCH_DIR / cid / uri)
        elif "bufferView" in im:
            bv = buffer_views[im["bufferView"]]
            off = bv.get("byteOffset", 0)
            raw_png = bin_data[off : off + bv["byteLength"]]
        else:
            raise ValueError(f"{cid}: image has neither uri nor bufferView")

        packed_png = downscale_png(raw_png, MAX_TEX_DIM)
        pil_im = Image.open(io.BytesIO(packed_png))
        tex_dims.append(f"{pil_im.width}x{pil_im.height}")

        pad = (-len(new_bin)) % 4
        new_bin.extend(b"\x00" * pad)
        bv_off = len(new_bin)
        new_bin.extend(packed_png)

        bv_idx = len(rebuilt_bvs)
        rebuilt_bvs.append({
            "buffer": 0,
            "byteOffset": bv_off,
            "byteLength": len(packed_png),
        })
        im["bufferView"] = bv_idx
        im["mimeType"] = "image/png"

    j["bufferViews"] = rebuilt_bvs
    buffers[0] = {"byteLength": len(new_bin)}
    j["buffers"] = [buffers[0]]

    out_bytes = build_glb(j, bytes(new_bin))
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    out_path = OUT_DIR / f"{cid}.glb"
    out_path.write_bytes(out_bytes)

    sha = hashlib.sha256(out_bytes).hexdigest()
    tris, pmin, pmax = count_tris_and_bounds(j)
    credit_lines = [l.strip() for l in license_txt.splitlines() if "This work is based on" in l]
    credit = credit_lines[0] if credit_lines else license_txt.strip().splitlines()[-1]
    print(f"Packed {cid:14s}: {len(out_bytes):7d} B | tris={tris:6d} | tex={tex_dims} | sha={sha[:12]}")
    return {
        "id": cid,
        "source": f"Hakimba/cartouche@{CARTOUCHE_SHA}:app/carousel/consoles/{cid}/{cid}.glb",
        "output": str(out_path.relative_to(ROOT)),
        "bytes": len(out_bytes),
        "triangles": tris,
        "textures": tex_dims,
        "sha256": sha,
        "credit": credit,
    }


def main():
    entries = [pack_console(cid) for cid in CONSOLES]
    manifest = {
        "upstream_repo": "https://github.com/Hakimba/cartouche",
        "upstream_commit": CARTOUCHE_SHA,
        "max_texture_dim": MAX_TEX_DIM,
        "imported_consoles": entries,
    }
    MANIFEST_PATH.write_text(json.dumps(manifest, indent=2) + "\n")
    total_kb = sum(e["bytes"] for e in entries) / 1024.0
    print(f"\nImported {len(entries)} consoles, total {total_kb:.1f} KiB -> {OUT_DIR}")


if __name__ == "__main__":
    main()
