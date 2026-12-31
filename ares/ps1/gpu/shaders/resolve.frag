//Lazy colour-attachment -> authoritative 16-bit VRAM resolve pass.
//Reads the 5-bit RGB + mask-bit RGBA8 colour target (with the PS1 UNORM decode bias) and packs the
//exact 16-bit PS1 VRAM word into the R16_UINT raw target. At N>1 it samples subpixel (0,0) of each
//Nx block, which by construction equals the exact canonical 1x result.
layout(set = 0, binding = 0) uniform sampler2D colorImage;

layout(push_constant) uniform ResolvePush {
  uint scale;
} pc;

layout(location = 0) out uint outRaw;

int decode5(float value) {
  return clamp(int(floor(value * 31.0 + 0.2)), 0, 31);
}

void main() {
  ivec2 p = ivec2(gl_FragCoord.xy);
  int scale = int(max(pc.scale, 1u));
  vec4 c = texelFetch(colorImage, p * scale, 0);
  uint r5 = uint(decode5(c.r));
  uint g5 = uint(decode5(c.g));
  uint b5 = uint(decode5(c.b));
  uint mask = c.a > 0.5 ? 1u : 0u;
  outRaw = r5 | (g5 << 5u) | (b5 << 10u) | (mask << 15u);
}
