//Refreshes the GPU texture/CLUT cache shadow to match the software texture cache state after a draw (or before,
//for the CLUT snapshot loadCLUTCache() takes at a draw's start). One invocation per cache entry (256).
layout(std430, set = 0, binding = 1) buffer Vram {
  uint vram[];
};

layout(std430, set = 0, binding = 2) buffer State {
  uint cacheTags[256];
  uint cacheData[1024];
  uint clutData[256];
};

//Per cache update op: 256 new tags followed by 8 dirty-mask words.
layout(std430, set = 0, binding = 3) readonly buffer Meta {
  uint meta[];
};

layout(push_constant) uniform CachePush {
  uint metaOffset;
  uint updateTexture;
  uint updateClut;
  uint clutCount;
  uint paletteX;
  uint paletteY;
  uint keepData;
} pc;

layout(location = 0) out vec4 unusedOutput;

uint readVram(int row, int col) {
  return vram[(uint(row) & 511u) * 1024u + (uint(col) & 1023u)] & 0xffffu;
}

void main() {
  uint index = uint(gl_FragCoord.x);

  if(pc.updateTexture != 0u) {
    uint newTag = meta[pc.metaOffset + index];
    bool dirty = ((meta[pc.metaOffset + 256u + index / 32u] >> (index % 32u)) & 1u) != 0u;
    if(cacheTags[index] != newTag || dirty) {
      if(pc.keepData == 0u) {
        if(newTag < 0x100000u) {
          uint y = (newTag >> 11u) & 511u;
          uint base = ((newTag & 0x7f8u) >> 1u) & 0x3fcu;
          for(uint k = 0u; k < 4u; k++) {
            cacheData[index * 4u + k] = readVram(int(y), int((base + k) & 1023u));
          }
        } else {
          for(uint k = 0u; k < 4u; k++) cacheData[index * 4u + k] = 0x7fffu;
        }
      }
      cacheTags[index] = newTag;
    }
  }

  if(pc.updateClut != 0u && index < pc.clutCount) {
    clutData[index] = readVram(int(pc.paletteY & 511u), int((pc.paletteX + index) & 1023u));
  }
}
