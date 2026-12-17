#!/usr/bin/env node
/**
 * Deterministic generator for Phobos's 5 original 3D game box GLB models:
 *   android/app/src/main/assets/carts/boxes/{box_psp,box_jewel,box_wide,box_square,box_tall}.glb
 *
 * Zero external dependencies. Matches the coordinate and UV conventions of
 * android/app/src/main/assets/carts/carts/{gb,sfc}.glb + CartMaterials.kt:
 *   - +Z front, +Y up, +X right, centered at (0, 0, 0)
 *   - Materials: "shell" (beveled body) and "label" (front cover quad on +Z)
 *   - Cover UVs: u=0 left, u=1 right, v=1 top (+Y), v=0 bottom (-Y)
 *     (CartMaterials.texture() flips Android Bitmap rows on upload, so v=1 is top)
 *   - Pure glTF 2.0 binary GLB, no extensionsRequired, compatible with CartGlbLabelPatch
 */

import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const OUT_DIR = path.resolve(__dirname, "../../android/app/src/main/assets/carts/boxes");

class MeshBuilder {
  constructor() {
    this.positions = [];
    this.normals = [];
    this.uvs = [];
    this.indices = [];
  }

  addQuad(p0, p1, p2, p3, n, uv0 = [0, 0], uv1 = [1, 0], uv2 = [1, 1], uv3 = [0, 1]) {
    const base = this.positions.length / 3;
    for (const [p, uv] of [[p0, uv0], [p1, uv1], [p2, uv2], [p3, uv3]]) {
      this.positions.push(p[0], p[1], p[2]);
      this.normals.push(n[0], n[1], n[2]);
      this.uvs.push(uv[0], uv[1]);
    }
    this.indices.push(base, base + 1, base + 2, base, base + 2, base + 3);
  }

  addTri(p0, p1, p2, n) {
    const base = this.positions.length / 3;
    for (const p of [p0, p1, p2]) {
      this.positions.push(p[0], p[1], p[2]);
      this.normals.push(n[0], n[1], n[2]);
      this.uvs.push(0, 0);
    }
    this.indices.push(base, base + 1, base + 2);
  }

  /**
   * Adds a chamfered/beveled box centered at (cx, cy, cz) with half-extents (hx, hy, hz) and bevel b.
   * All faces have clean outward normals and CCW winding.
   */
  addBeveledBox(cx, cy, cz, hx, hy, hz, b) {
    const ix = hx - b;
    const iy = hy - b;
    const iz = hz - b;
    const x0 = cx - hx, x1 = cx - ix, x2 = cx + ix, x3 = cx + hx;
    const y0 = cy - hy, y1 = cy - iy, y2 = cy + iy, y3 = cy + hy;
    const z0 = cz - hz, z1 = cz - iz, z2 = cz + iz, z3 = cz + hz;

    // 6 main flat faces
    this.addQuad([x1, y1, z3], [x2, y1, z3], [x2, y2, z3], [x1, y2, z3], [0, 0, 1]);   // +Z front
    this.addQuad([x2, y1, z0], [x1, y1, z0], [x1, y2, z0], [x2, y2, z0], [0, 0, -1]);  // -Z back
    this.addQuad([x3, y1, z2], [x3, y1, z1], [x3, y2, z1], [x3, y2, z2], [1, 0, 0]);   // +X right
    this.addQuad([x0, y1, z1], [x0, y1, z2], [x0, y2, z2], [x0, y2, z1], [-1, 0, 0]);  // -X left
    this.addQuad([x1, y3, z2], [x2, y3, z2], [x2, y3, z1], [x1, y3, z1], [0, 1, 0]);   // +Y top
    this.addQuad([x1, y0, z1], [x2, y0, z1], [x2, y0, z2], [x1, y0, z2], [0, -1, 0]);  // -Y bottom

    const s2 = Math.SQRT1_2;
    // 12 edge chamfers
    // Front (+Z) edges
    this.addQuad([x1, y2, z3], [x2, y2, z3], [x2, y3, z2], [x1, y3, z2], [0, s2, s2]);   // +Z/+Y
    this.addQuad([x1, y0, z2], [x2, y0, z2], [x2, y1, z3], [x1, y1, z3], [0, -s2, s2]);  // +Z/-Y
    this.addQuad([x2, y1, z3], [x3, y1, z2], [x3, y2, z2], [x2, y2, z3], [s2, 0, s2]);   // +Z/+X
    this.addQuad([x0, y1, z2], [x1, y1, z3], [x1, y2, z3], [x0, y2, z2], [-s2, 0, s2]);  // +Z/-X

    // Back (-Z) edges
    this.addQuad([x2, y2, z0], [x1, y2, z0], [x1, y3, z1], [x2, y3, z1], [0, s2, -s2]);  // -Z/+Y
    this.addQuad([x2, y0, z1], [x1, y0, z1], [x1, y1, z0], [x2, y1, z0], [0, -s2, -s2]); // -Z/-Y
    this.addQuad([x3, y1, z1], [x2, y1, z0], [x2, y2, z0], [x3, y2, z1], [s2, 0, -s2]);  // -Z/+X
    this.addQuad([x1, y1, z0], [x0, y1, z1], [x0, y2, z1], [x1, y2, z0], [-s2, 0, -s2]); // -Z/-X

    // Side (X/Y) edges
    this.addQuad([x2, y3, z2], [x3, y2, z2], [x3, y2, z1], [x2, y3, z1], [s2, s2, 0]);   // +X/+Y
    this.addQuad([x0, y2, z2], [x1, y3, z2], [x1, y3, z1], [x0, y2, z1], [-s2, s2, 0]);  // -X/+Y
    this.addQuad([x3, y1, z2], [x2, y0, z2], [x2, y0, z1], [x3, y1, z1], [s2, -s2, 0]);  // +X/-Y
    this.addQuad([x1, y0, z2], [x0, y1, z2], [x0, y1, z1], [x1, y0, z1], [-s2, -s2, 0]); // -X/-Y

    // 8 corner triangles
    const s3 = 1 / Math.sqrt(3);
    this.addTri([x2, y2, z3], [x3, y2, z2], [x2, y3, z2], [s3, s3, s3]);     // +X +Y +Z
    this.addTri([x1, y2, z3], [x1, y3, z2], [x0, y2, z2], [-s3, s3, s3]);    // -X +Y +Z
    this.addTri([x2, y1, z3], [x2, y0, z2], [x3, y1, z2], [s3, -s3, s3]);    // +X -Y +Z
    this.addTri([x1, y1, z3], [x0, y1, z2], [x1, y0, z2], [-s3, -s3, s3]);   // -X -Y +Z

    this.addTri([x2, y2, z0], [x2, y3, z1], [x3, y2, z1], [s3, s3, -s3]);    // +X +Y -Z
    this.addTri([x1, y2, z0], [x0, y2, z1], [x1, y3, z1], [-s3, s3, -s3]);   // -X +Y -Z
    this.addTri([x2, y1, z0], [x3, y1, z1], [x2, y0, z1], [s3, -s3, -s3]);   // +X -Y -Z
    this.addTri([x1, y1, z0], [x1, y0, z1], [x0, y1, z1], [-s3, -s3, -s3]);  // -X -Y -Z
  }
}

function bounds(arr, comps) {
  const min = new Array(comps).fill(Infinity);
  const max = new Array(comps).fill(-Infinity);
  for (let i = 0; i < arr.length; i += comps) {
    for (let c = 0; c < comps; c++) {
      const v = arr[i + c];
      if (v < min[c]) min[c] = v;
      if (v > max[c]) max[c] = v;
    }
  }
  return { min, max };
}

function buildGlb(spec) {
  const shell = new MeshBuilder();
  const hx = spec.w / 2;
  const hy = spec.h / 2;
  const hz = spec.d / 2;

  // Main beveled box body
  shell.addBeveledBox(0, 0, 0, hx, hy, hz, spec.bevel);

  // Optional spine hinge ridge on the -X side (for jewel case & PSP keep-case)
  if (spec.spineWidth > 0) {
    const sw = spec.spineWidth;
    const scx = -hx + sw / 2;
    const sd = hz + spec.spineExtraZ;
    shell.addBeveledBox(scx, 0, 0, sw / 2, hy * 0.995, sd, Math.min(spec.bevel * 0.6, sw * 0.25));
  }

  // Front cover quad ("label") sitting slightly proud of +Z face
  const label = new MeshBuilder();
  const lx0 = -hx + spec.coverInsetLeft;
  const lx1 = hx - spec.coverInset;
  const ly0 = -hy + spec.coverInset;
  const ly1 = hy - spec.coverInset;
  const lz = hz + 0.002;
  // CCW from +Z: BL -> BR -> TR -> TL
  // UVs: u=0 left, u=1 right, v=0 bottom (-Y), v=1 top (+Y)
  label.addQuad(
    [lx0, ly0, lz],
    [lx1, ly0, lz],
    [lx1, ly1, lz],
    [lx0, ly1, lz],
    [0, 0, 1],
    [0, 0],
    [1, 0],
    [1, 1],
    [0, 1],
  );

  // Pack binary buffer
  const chunks = [];
  const bufferViews = [];
  const accessors = [];
  let byteOffset = 0;

  function appendTyped(arr, TypedArray, target, accessorSpec) {
    const pad = (4 - (byteOffset % 4)) % 4;
    if (pad > 0) {
      chunks.push(Buffer.alloc(pad));
      byteOffset += pad;
    }
    const data = Buffer.from(new TypedArray(arr).buffer);
    chunks.push(data);
    const bvIndex = bufferViews.length;
    bufferViews.push({
      buffer: 0,
      byteOffset,
      byteLength: data.length,
      target,
    });
    byteOffset += data.length;

    const accIndex = accessors.length;
    accessors.push({
      bufferView: bvIndex,
      ...accessorSpec,
    });
    return accIndex;
  }

  function addMeshAccessors(builder) {
    const posB = bounds(builder.positions, 3);
    const uvB = bounds(builder.uvs, 2);
    const posAcc = appendTyped(builder.positions, Float32Array, 34962, {
      componentType: 5126,
      count: builder.positions.length / 3,
      type: "VEC3",
      min: posB.min,
      max: posB.max,
    });
    const normAcc = appendTyped(builder.normals, Float32Array, 34962, {
      componentType: 5126,
      count: builder.normals.length / 3,
      type: "VEC3",
    });
    const uvAcc = appendTyped(builder.uvs, Float32Array, 34962, {
      componentType: 5126,
      count: builder.uvs.length / 2,
      type: "VEC2",
      min: uvB.min,
      max: uvB.max,
    });
    const idxAcc = appendTyped(builder.indices, Uint16Array, 34963, {
      componentType: 5123,
      count: builder.indices.length,
      type: "SCALAR",
    });
    return { posAcc, normAcc, uvAcc, idxAcc };
  }

  const shellAcc = addMeshAccessors(shell);
  const labelAcc = addMeshAccessors(label);

  const padBin = (4 - (byteOffset % 4)) % 4;
  if (padBin > 0) {
    chunks.push(Buffer.alloc(padBin));
    byteOffset += padBin;
  }
  const binBuf = Buffer.concat(chunks);

  const gltf = {
    asset: {
      version: "2.0",
      generator: "phobos-bake-boxes",
    },
    scene: 0,
    scenes: [{ nodes: [0] }],
    nodes: [{ mesh: 0, name: spec.id }],
    materials: [
      {
        name: "shell",
        pbrMetallicRoughness: {
          baseColorFactor: [0.16, 0.16, 0.19, 1.0],
          metallicFactor: 0.0,
          roughnessFactor: 0.45,
        },
      },
      {
        name: "label",
        pbrMetallicRoughness: {
          baseColorFactor: [1.0, 1.0, 1.0, 1.0],
          metallicFactor: 0.0,
          roughnessFactor: 0.6,
        },
      },
    ],
    meshes: [
      {
        name: spec.id,
        primitives: [
          {
            attributes: {
              POSITION: shellAcc.posAcc,
              NORMAL: shellAcc.normAcc,
              TEXCOORD_0: shellAcc.uvAcc,
            },
            indices: shellAcc.idxAcc,
            material: 0,
          },
          {
            attributes: {
              POSITION: labelAcc.posAcc,
              NORMAL: labelAcc.normAcc,
              TEXCOORD_0: labelAcc.uvAcc,
            },
            indices: labelAcc.idxAcc,
            material: 1,
          },
        ],
      },
    ],
    buffers: [{ byteLength: binBuf.length }],
    bufferViews,
    accessors,
  };

  let jsonBuf = Buffer.from(JSON.stringify(gltf), "utf8");
  const jsonPad = (4 - (jsonBuf.length % 4)) % 4;
  if (jsonPad > 0) {
    jsonBuf = Buffer.concat([jsonBuf, Buffer.alloc(jsonPad, 0x20)]);
  }

  const totalLen = 12 + 8 + jsonBuf.length + 8 + binBuf.length;
  const header = Buffer.alloc(12);
  header.writeUInt32LE(0x46546C67, 0); // "glTF"
  header.writeUInt32LE(2, 4);
  header.writeUInt32LE(totalLen, 8);

  const jsonHead = Buffer.alloc(8);
  jsonHead.writeUInt32LE(jsonBuf.length, 0);
  jsonHead.writeUInt32LE(0x4E4F534A, 4); // "JSON"

  const binHead = Buffer.alloc(8);
  binHead.writeUInt32LE(binBuf.length, 0);
  binHead.writeUInt32LE(0x004E4942, 4); // "BIN\0"

  return Buffer.concat([header, jsonHead, jsonBuf, binHead, binBuf]);
}

const SPECS = [
  // 105 x 178 x 14 slim PSP UMD keep-case
  { id: "box_psp", w: 1.05, h: 1.78, d: 0.14, bevel: 0.022, spineWidth: 0.06, spineExtraZ: 0.008, coverInsetLeft: 0.075, coverInset: 0.03 },
  // 142 x 125 x 10 square CD jewel case with left spine hinge ridge
  { id: "box_jewel", w: 1.42, h: 1.25, d: 0.10, bevel: 0.016, spineWidth: 0.12, spineExtraZ: 0.008, coverInsetLeft: 0.135, coverInset: 0.025 },
  // 180 x 128 x 26 landscape cardboard box
  { id: "box_wide", w: 1.80, h: 1.28, d: 0.26, bevel: 0.026, spineWidth: 0, spineExtraZ: 0, coverInsetLeft: 0.03, coverInset: 0.03 },
  // 125 x 125 x 24 square handheld cardboard box
  { id: "box_square", w: 1.25, h: 1.25, d: 0.24, bevel: 0.024, spineWidth: 0, spineExtraZ: 0, coverInsetLeft: 0.03, coverInset: 0.03 },
  // 128 x 178 x 24 vertical console box/clamshell
  { id: "box_tall", w: 1.28, h: 1.78, d: 0.24, bevel: 0.026, spineWidth: 0, spineExtraZ: 0, coverInsetLeft: 0.03, coverInset: 0.03 },
];

fs.mkdirSync(OUT_DIR, { recursive: true });
for (const spec of SPECS) {
  const glb = buildGlb(spec);
  const outPath = path.join(OUT_DIR, `${spec.id}.glb`);
  fs.writeFileSync(outPath, glb);
  console.log(`wrote ${outPath} (${glb.length} bytes)`);
}
