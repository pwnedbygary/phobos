#!/usr/bin/env python3
"""Export Phobos-emulated Cartouche consoles and physical media via headless Godot 4.7.2-stable.

Only exports platforms Phobos actually emulates:
  Consoles (4 Godot-scene watertight models): gb, gba, n64, psx
  Cartridges (8): famicom_cart -> famicom, snes_pal_cart -> sfc, gb_cart -> gb, gbc_cart -> gbc,
                  gba_cart -> gba, n64_cart -> n64, master_cart -> sms, genesis_cart -> md
  Discs (2):      ps1_cd -> discs/psx.glb and discs/cd.glb
"""

import hashlib
import io
import json
import os
import struct
import subprocess
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
SCRATCH = Path("/home/garyb/Mounts/Hot Stick/.phobos-scratch")
GODOT_BIN = SCRATCH / "godot-4.7.2/Godot_v4.7.2-stable_linux.x86_64"
CARTOUCHE_REPO = SCRATCH / "cartouche-repo"
EXPORT_DIR = SCRATCH / "cartouche-godot-export"
ASSETS_CARTS = ROOT / "android/app/src/main/assets/carts"
MANIFEST_PATH = Path(__file__).resolve().parent / "MANIFEST.json"

MAX_TEX_DIM = 512
MAGIC_GLTF = 0x46546C67
CHUNK_JSON = 0x4E4F534A
CHUNK_BIN = 0x004E4942

GODOT_CONSOLES = ["gb", "gba", "n64", "psx"]
GODOT_CARTS = [
    ("famicom_cart", "famicom"),
    ("snes_pal_cart", "sfc"),
    ("gb_cart", "gb"),
    ("gbc_cart", "gbc"),
    ("gba_cart", "gba"),
    ("n64_cart", "n64"),
    ("master_cart", "sms"),
    ("genesis_cart", "md"),
]
GODOT_DISCS = [
    ("ps1_cd", "psx"),
    ("ps1_cd", "cd"),
]


def parse_glb(data: bytes):
    magic, ver, _ = struct.unpack_from("<III", data, 0)
    if magic != MAGIC_GLTF or ver != 2:
        raise ValueError(f"Invalid GLB header: {magic:#x} v{ver}")
    off = 12
    j = None
    b = b""
    while off + 8 <= len(data):
        clen, ctype = struct.unpack_from("<II", data, off)
        off += 8
        chunk = data[off : off + clen]
        off += clen
        if ctype == CHUNK_JSON:
            j = json.loads(chunk.decode("utf-8").rstrip("\x00 "))
        elif ctype == CHUNK_BIN:
            b = chunk
    return j, bytearray(b)


def build_glb(j: dict, b: bytes) -> bytes:
    jb = json.dumps(j, separators=(",", ":"), ensure_ascii=True).encode("utf-8")
    jb += b" " * ((-len(jb)) % 4)
    bp = bytes(b) + b"\x00" * ((-len(b)) % 4)
    total = 12 + 8 + len(jb) + 8 + len(bp)
    out = bytearray(total)
    struct.pack_into("<III", out, 0, MAGIC_GLTF, 2, total)
    pos = 12
    struct.pack_into("<II", out, pos, len(jb), CHUNK_JSON)
    pos += 8
    out[pos : pos + len(jb)] = jb
    pos += len(jb)
    struct.pack_into("<II", out, pos, len(bp), CHUNK_BIN)
    pos += 8
    out[pos : pos + len(bp)] = bp
    return bytes(out)


def downscale_png(raw: bytes, max_dim: int) -> tuple[bytes, str]:
    img = Image.open(io.BytesIO(raw))
    if max(img.width, img.height) > max_dim:
        s = max_dim / max(img.width, img.height)
        img = img.resize((max(1, round(img.width * s)), max(1, round(img.height * s))), Image.Resampling.LANCZOS)
    buf = io.BytesIO()
    img.save(buf, format="PNG", optimize=True)
    return buf.getvalue(), f"{img.width}x{img.height}"


def repack_images(j: dict, bin_data: bytearray, max_dim: int = MAX_TEX_DIM) -> tuple[dict, bytearray, list[str]]:
    images = j.get("images", [])
    bvs = j.setdefault("bufferViews", [])
    old_img_bvs = {im["bufferView"] for im in images if "bufferView" in im}
    new_bin = bytearray()
    rebuilt_bvs = []
    remap = {}
    for idx, bv in enumerate(bvs):
        if idx in old_img_bvs:
            continue
        off = bv.get("byteOffset", 0)
        new_bin.extend(b"\x00" * ((-len(new_bin)) % 4))
        new_off = len(new_bin)
        new_bin.extend(bin_data[off : off + bv["byteLength"]])
        nbv = dict(bv)
        nbv["buffer"] = 0
        nbv["byteOffset"] = new_off
        remap[idx] = len(rebuilt_bvs)
        rebuilt_bvs.append(nbv)

    for acc in j.get("accessors", []):
        if "bufferView" in acc:
            acc["bufferView"] = remap[acc["bufferView"]]
        if "sparse" in acc:
            sp = acc["sparse"]
            if "indices" in sp and "bufferView" in sp["indices"]:
                sp["indices"]["bufferView"] = remap[sp["indices"]["bufferView"]]
            if "values" in sp and "bufferView" in sp["values"]:
                sp["values"]["bufferView"] = remap[sp["values"]["bufferView"]]

    tex_dims = []
    for im in images:
        bv = bvs[im["bufferView"]]
        raw = bytes(bin_data[bv.get("byteOffset", 0) : bv.get("byteOffset", 0) + bv["byteLength"]])
        packed, dim = downscale_png(raw, max_dim)
        tex_dims.append(dim)
        new_bin.extend(b"\x00" * ((-len(new_bin)) % 4))
        boff = len(new_bin)
        new_bin.extend(packed)
        im.pop("uri", None)
        im["bufferView"] = len(rebuilt_bvs)
        im["mimeType"] = "image/png"
        rebuilt_bvs.append({"buffer": 0, "byteOffset": boff, "byteLength": len(packed)})

    j["bufferViews"] = rebuilt_bvs
    j["buffers"] = [{"byteLength": len(new_bin)}]
    return j, new_bin, tex_dims


def flip_label_uv_if_needed(j: dict, bin_data: bytearray):
    """Align Label TEXCOORD_0 so +Y (top) is v=1 and -Y (bottom) is v=0, matching CartMaterials.kt."""
    accessors = j.get("accessors", [])
    bvs = j.get("bufferViews", [])
    for n in j.get("nodes", []):
        if n.get("name") != "Label" or "mesh" not in n:
            continue
        for p in j["meshes"][n["mesh"]]["primitives"]:
            attrs = p.get("attributes", {})
            if "POSITION" not in attrs or "TEXCOORD_0" not in attrs:
                continue
            pa = accessors[attrs["POSITION"]]
            ua_idx = attrs["TEXCOORD_0"]
            ua = accessors[ua_idx]
            pbv = bvs[pa["bufferView"]]
            ubv = bvs[ua["bufferView"]]
            po = pbv.get("byteOffset", 0) + pa.get("byteOffset", 0)
            uo = ubv.get("byteOffset", 0) + ua.get("byteOffset", 0)
            ps = pbv.get("byteStride", 12)
            us = ubv.get("byteStride", 8)

            ys = []
            for k in range(pa["count"]):
                _, py, _ = struct.unpack_from("<fff", bin_data, po + k * ps)
                _, v = struct.unpack_from("<ff", bin_data, uo + k * us)
                ys.append((py, v))
            v_low = min(ys, key=lambda x: x[0])[1]
            v_high = max(ys, key=lambda x: x[0])[1]
            if v_low > v_high:
                # Copy UV accessor into a fresh bufferView so no sibling mesh is affected
                new_uv = bytearray()
                min_u, max_u = float("inf"), float("-inf")
                min_v, max_v = float("inf"), float("-inf")
                for k in range(ua["count"]):
                    u, v = struct.unpack_from("<ff", bin_data, uo + k * us)
                    nv = 1.0 - v
                    new_uv.extend(struct.pack("<ff", u, nv))
                    min_u = min(min_u, u)
                    max_u = max(max_u, u)
                    min_v = min(min_v, nv)
                    max_v = max(max_v, nv)
                bin_data.extend(b"\x00" * ((-len(bin_data)) % 4))
                new_off = len(bin_data)
                bin_data.extend(new_uv)
                new_bv_idx = len(bvs)
                bvs.append({"buffer": 0, "byteOffset": new_off, "byteLength": len(new_uv)})
                new_ua = dict(ua)
                new_ua["bufferView"] = new_bv_idx
                new_ua["byteOffset"] = 0
                if "min" in new_ua:
                    new_ua["min"] = [min_u, min_v]
                if "max" in new_ua:
                    new_ua["max"] = [max_u, max_v]
                new_ua_idx = len(accessors)
                accessors.append(new_ua)
                attrs["TEXCOORD_0"] = new_ua_idx
                j["buffers"][0]["byteLength"] = len(bin_data)


def tag_media_materials(j: dict, is_disc: bool):
    """Name media materials so CartGlbLabelPatch and CartMaterials find 'label', 'shell', 'disc', 'hub'."""
    mats = j.get("materials", [])
    for n in j.get("nodes", []):
        if "mesh" not in n:
            continue
        name = n.get("name", "")
        target_mat = None
        if name == "Label":
            target_mat = "label"
        elif is_disc and name == "Mirror":
            target_mat = "disc"
        elif is_disc and name == "Shell":
            target_mat = "hub"
        elif not is_disc and name == "Shell":
            target_mat = "shell"
        if target_mat is None:
            continue
        for p in j["meshes"][n["mesh"]]["primitives"]:
            mi = p.get("material")
            if mi is not None and mi < len(mats):
                mats[mi]["name"] = target_mat


def count_tris(j: dict) -> int:
    tris = 0
    accessors = j.get("accessors", [])
    for m in j.get("meshes", []):
        for p in m.get("primitives", []):
            if "indices" in p:
                tris += accessors[p["indices"]]["count"] // 3
    return tris


def run_godot_exports():
    EXPORT_DIR.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, GODOT=str(GODOT_BIN))
    subprocess.run(
        [str(GODOT_BIN), "--headless", "--path", str(CARTOUCHE_REPO / "app"), "--import"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        timeout=300,
    )
    items = GODOT_CONSOLES + [src for src, _ in GODOT_CARTS] + ["ps1_cd"]
    for item in items:
        glb_out = EXPORT_DIR / f"{item}.glb"
        if glb_out.is_file() and glb_out.stat().st_size > 0:
            continue
        subprocess.run(
            [str(CARTOUCHE_REPO / "scripts/export_console.sh"), item, str(EXPORT_DIR)],
            env=env,
            check=True,
            timeout=120,
        )


def process_console(cid: str) -> dict:
    src = EXPORT_DIR / f"{cid}.glb"
    j, bin_data = parse_glb(src.read_bytes())
    j, bin_data, tex_dims = repack_images(j, bin_data, MAX_TEX_DIM)
    out_bytes = build_glb(j, bin_data)
    out_path = ASSETS_CARTS / "consoles" / f"{cid}.glb"
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(out_bytes)
    tris = count_tris(j)
    sha = hashlib.sha256(out_bytes).hexdigest()
    print(f"Console {cid:12s}: {len(out_bytes):7d} B | tris={tris:5d} | tex={len(tex_dims)} | sha={sha[:12]}")
    return {
        "id": cid,
        "source": f"Hakimba/cartouche@6698c1314353d6d210e36b278a7344ad2ac665a2:app/carousel/consoles/{cid}/",
        "output": str(out_path.relative_to(ROOT)),
        "bytes": len(out_bytes),
        "triangles": tris,
        "textures": tex_dims,
        "sha256": sha,
    }


def process_media(src_name: str, out_name: str, is_disc: bool) -> dict:
    src = EXPORT_DIR / f"{src_name}.glb"
    j, bin_data = parse_glb(src.read_bytes())
    tag_media_materials(j, is_disc=is_disc)
    flip_label_uv_if_needed(j, bin_data)
    j, bin_data, tex_dims = repack_images(j, bin_data, MAX_TEX_DIM)
    out_bytes = build_glb(j, bin_data)
    sub = "discs" if is_disc else "carts"
    out_path = ASSETS_CARTS / sub / f"{out_name}.glb"
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(out_bytes)
    tris = count_tris(j)
    sha = hashlib.sha256(out_bytes).hexdigest()
    print(f"Media   {sub}/{out_name:10s}: {len(out_bytes):7d} B | tris={tris:5d} | tex={len(tex_dims)} | sha={sha[:12]}")
    return {
        "id": f"{sub}/{out_name}",
        "source": f"Hakimba/cartouche@6698c1314353d6d210e36b278a7344ad2ac665a2:app/carousel/media/{src_name}/",
        "output": str(out_path.relative_to(ROOT)),
        "bytes": len(out_bytes),
        "triangles": tris,
        "textures": tex_dims,
        "sha256": sha,
    }


def main():
    run_godot_exports()
    godot_consoles = [process_console(c) for c in GODOT_CONSOLES]
    godot_media = [process_media(src, dst, is_disc=False) for src, dst in GODOT_CARTS]
    godot_media += [process_media(src, dst, is_disc=True) for src, dst in GODOT_DISCS]

    manifest = json.loads(MANIFEST_PATH.read_text()) if MANIFEST_PATH.is_file() else {}
    manifest["godot_exported_consoles"] = godot_consoles
    manifest["godot_exported_media"] = godot_media
    MANIFEST_PATH.write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"\nExported {len(godot_consoles)} consoles and {len(godot_media)} media GLBs.")


if __name__ == "__main__":
    main()
