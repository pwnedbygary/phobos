#!/usr/bin/env python3
"""Drop-in validator and texture-packer for artist/Blender console GLB models.

Usage:
  python3 tools/cartouche/import_console_glb.py <model_id> <input.glb> \
      --credit "Model attribution / license" [--max-tex 512]
"""

import argparse
import hashlib
import io
import json
import struct
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
OUT_DIR = ROOT / "android/app/src/main/assets/carts/consoles"
MANIFEST_PATH = Path(__file__).resolve().parent / "MANIFEST.json"

MAGIC_GLTF = 0x46546C67
CHUNK_JSON = 0x4E4F534A
CHUNK_BIN = 0x004E4942


def downscale_png(raw: bytes, max_dim: int) -> tuple[bytes, str]:
    img = Image.open(io.BytesIO(raw))
    if max(img.width, img.height) > max_dim:
        s = max_dim / max(img.width, img.height)
        img = img.resize((max(1, round(img.width * s)), max(1, round(img.height * s))), Image.Resampling.LANCZOS)
    buf = io.BytesIO()
    img.save(buf, format="PNG", optimize=True)
    return buf.getvalue(), f"{img.width}x{img.height}"


def parse_glb(data: bytes):
    magic, ver, _ = struct.unpack_from("<III", data, 0)
    if magic != MAGIC_GLTF or ver != 2:
        raise ValueError(f"Invalid GLB header: magic={magic:#x}, ver={ver}")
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
    if j is None:
        raise ValueError("Missing JSON chunk")
    return j, b


def build_glb(j: dict, b: bytes) -> bytes:
    jb = json.dumps(j, separators=(",", ":"), ensure_ascii=True).encode("utf-8")
    jb += b" " * ((-len(jb)) % 4)
    bp = b + b"\x00" * ((-len(b)) % 4)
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


def check_mesh_stats(j: dict, bin_data: bytes):
    tris = 0
    accessors = j.get("accessors", [])
    bvs = j.get("bufferViews", [])
    boundary_edges = 0
    non_manifold_edges = 0
    for m in j.get("meshes", []):
        for p in m.get("primitives", []):
            if "indices" not in p:
                continue
            ia = accessors[p["indices"]]
            tris += ia["count"] // 3
            if ia["componentType"] in (5123, 5125) and "bufferView" in ia:
                bv = bvs[ia["bufferView"]]
                off = bv.get("byteOffset", 0) + ia.get("byteOffset", 0)
                fmt = "<H" if ia["componentType"] == 5123 else "<I"
                step = 2 if ia["componentType"] == 5123 else 4
                idxs = [struct.unpack_from(fmt, bin_data, off + i * step)[0] for i in range(ia["count"])]
                edges = {}
                for i in range(0, len(idxs) - 2, 3):
                    tri = (idxs[i], idxs[i + 1], idxs[i + 2])
                    for a, b in ((tri[0], tri[1]), (tri[1], tri[2]), (tri[2], tri[0])):
                        e = (a, b) if a < b else (b, a)
                        edges[e] = edges.get(e, 0) + 1
                boundary_edges += sum(1 for c in edges.values() if c == 1)
                non_manifold_edges += sum(1 for c in edges.values() if c > 2)
    return tris, boundary_edges, non_manifold_edges


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("model_id", help="Target filename base under assets/carts/consoles/")
    parser.add_argument("input_glb", help="Path to source artist/Blender GLB")
    parser.add_argument("--credit", required=True, help="License/author attribution")
    parser.add_argument("--max-tex", type=int, default=512, help="Max texture dimension (default 512)")
    args = parser.parse_args()

    src_path = Path(args.input_glb).resolve()
    j, bin_data = parse_glb(src_path.read_bytes())
    if j.get("extensionsRequired"):
        raise ValueError(f"Unsupported extensionsRequired: {j['extensionsRequired']}")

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
        if "uri" in im:
            raw = (src_path.parent / im.pop("uri")).read_bytes()
        elif "bufferView" in im:
            bv = bvs[im["bufferView"]]
            raw = bin_data[bv.get("byteOffset", 0) : bv.get("byteOffset", 0) + bv["byteLength"]]
        else:
            raise ValueError("Image without uri or bufferView")
        packed, dim = downscale_png(raw, args.max_tex)
        tex_dims.append(dim)
        new_bin.extend(b"\x00" * ((-len(new_bin)) % 4))
        boff = len(new_bin)
        new_bin.extend(packed)
        im["bufferView"] = len(rebuilt_bvs)
        im["mimeType"] = "image/png"
        rebuilt_bvs.append({"buffer": 0, "byteOffset": boff, "byteLength": len(packed)})

    j["bufferViews"] = rebuilt_bvs
    j["buffers"] = [{"byteLength": len(new_bin)}]
    out_bytes = build_glb(j, bytes(new_bin))

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    out_path = OUT_DIR / f"{args.model_id}.glb"
    out_path.write_bytes(out_bytes)
    tris, b_edges, nm_edges = check_mesh_stats(j, new_bin)
    sha = hashlib.sha256(out_bytes).hexdigest()

    if MANIFEST_PATH.is_file():
        m = json.loads(MANIFEST_PATH.read_text())
        custom = [e for e in m.get("custom_consoles", []) if e["id"] != args.model_id]
        custom.append({
            "id": args.model_id,
            "output": str(out_path.relative_to(ROOT)),
            "bytes": len(out_bytes),
            "triangles": tris,
            "textures": tex_dims,
            "sha256": sha,
            "credit": args.credit,
        })
        m["custom_consoles"] = sorted(custom, key=lambda x: x["id"])
        MANIFEST_PATH.write_text(json.dumps(m, indent=2) + "\n")

    print(
        f"Imported {args.model_id}.glb ({len(out_bytes)} B, {tris} tris, "
        f"boundary_edges={b_edges}, non_manifold={nm_edges}, tex={tex_dims}) -> {out_path}"
    )


if __name__ == "__main__":
    main()
