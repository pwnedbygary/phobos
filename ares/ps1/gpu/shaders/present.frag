//Present pass: samples the R32_UINT PS1 scanout canvas (raw Screen color values) with nearest filtering,
//aspect-fits into the swapchain extent (black bars where needed), and converts to RGBA8 exactly as the
//frontend's Screen palette conversion does for 15bpp and 24bpp. When stretch is set (hi-res display output,
//which is already the view-only picture), it fills the whole extent as the SurfaceView bounds do.
layout(set = 0, binding = 0) uniform usampler2D scanImage;

layout(push_constant) uniform PresentPush {
  uint srcX;
  uint srcY;
  uint srcWidth;
  uint srcHeight;
  uint extentWidth;
  uint extentHeight;
  uint stretch;
} pc;

layout(location = 0) out vec4 outColor;

vec4 convertRaw(uint p) {
  uint r, g, b;
  if(p < (1u << 24)) {
    r = p & 0xffu;
    g = (p >> 8u) & 0xffu;
    b = (p >> 16u) & 0xffu;
  } else {
    uint r5 = p & 31u;
    uint g5 = (p >> 5u) & 31u;
    uint b5 = (p >> 10u) & 31u;
    r = (r5 << 3u) | (r5 >> 2u);
    g = (g5 << 3u) | (g5 >> 2u);
    b = (b5 << 3u) | (b5 >> 2u);
  }
  return vec4(float(r) / 255.0, float(g) / 255.0, float(b) / 255.0, 1.0);
}

void main() {
  float extentW = float(pc.extentWidth);
  float extentH = float(pc.extentHeight);
  float srcW = float(pc.srcWidth);
  float srcH = float(pc.srcHeight);
  if(extentW <= 0.0 || extentH <= 0.0 || srcW <= 0.0 || srcH <= 0.0) {
    outColor = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }
  float nx;
  float ny;
  if(pc.stretch != 0u) {
    vec2 frag = gl_FragCoord.xy;
    nx = frag.x / extentW;
    ny = frag.y / extentH;
    if(frag.x < 0.0 || frag.y < 0.0 || frag.x >= extentW || frag.y >= extentH) {
      outColor = vec4(0.0, 0.0, 0.0, 1.0);
      return;
    }
  } else {
    float scale = min(extentW / srcW, extentH / srcH);
    float dispW = srcW * scale;
    float dispH = srcH * scale;
    float offX = (extentW - dispW) * 0.5;
    float offY = (extentH - dispH) * 0.5;
    vec2 frag = gl_FragCoord.xy;
    if(frag.x < offX || frag.y < offY || frag.x >= offX + dispW || frag.y >= offY + dispH) {
      outColor = vec4(0.0, 0.0, 0.0, 1.0);
      return;
    }
    nx = (frag.x - offX) / dispW;
    ny = (frag.y - offY) / dispH;
  }
  ivec2 maxCoord = ivec2(textureSize(scanImage, 0)) - ivec2(1, 1);
  ivec2 coord = ivec2(int(pc.srcX) + int(floor(nx * srcW)), int(pc.srcY) + int(floor(ny * srcH)));
  coord = clamp(coord, ivec2(0, 0), maxCoord);
  outColor = convertRaw(texelFetch(scanImage, coord, 0).r);
}
