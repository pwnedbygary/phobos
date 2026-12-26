//Raw 16-bit VRAM -> RGBA8 colour target unpack pass (host uploads / software-resume sync).
//Writes exact 5-bit RGB levels (c5/31) and the PS1 mask bit in alpha, upscaled N-times by pixel
//replication for the selected internal resolution.
layout(set = 0, binding = 0) uniform usampler2D rawImage;

layout(push_constant) uniform UnpackPush {
  uint targetScale;
  uint rowBase;
  uint rows;
  uint width;
} pc;

layout(location = 0) out vec4 outColor;

void main() {
  ivec2 p = ivec2(gl_FragCoord.xy);
  int scale = int(max(pc.targetScale, 1u));
  ivec2 source = ivec2(p.x / scale, p.y / scale);
  source = clamp(source, ivec2(0, 0), ivec2(1023, 511));
  uint word = texelFetch(rawImage, source, 0).r & 0xffffu;
  uint r5 = word & 31u;
  uint g5 = (word >> 5u) & 31u;
  uint b5 = (word >> 10u) & 31u;
  float mask = ((word >> 15u) & 1u) != 0u ? 1.0 : 0.0;
  outColor = vec4(float(r5) / 31.0, float(g5) / 31.0, float(b5) / 31.0, mask);
}
