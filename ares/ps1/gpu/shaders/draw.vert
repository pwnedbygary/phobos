//Hardware PS1 GPU draw vertex shader (color-attachment renderer).
//Each hardware vertex carries its target-space position and the full flat per-primitive state
//(texture page/CLUT/window, colour/UV fixed-point planes, PS1 scanline edge setup). Geometry is a
//VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST so triangles, quads, rectangles, lines and fills all batch
//through one pipeline and one render pass.
layout(location = 0) in vec2 aPos;
layout(location = 1) in ivec4 aState;
layout(location = 2) in ivec4 aColorBase;
layout(location = 3) in ivec4 aColorDelta;
layout(location = 4) in ivec4 aColorDelta2;
layout(location = 5) in ivec4 aUvBase;
layout(location = 6) in ivec4 aUvDelta;
layout(location = 7) in ivec4 aTex0;
layout(location = 8) in ivec4 aTex1;
layout(location = 9) in ivec4 aTex2;
layout(location = 10) in ivec4 aPart0;
layout(location = 11) in ivec4 aPart1;
layout(location = 12) in ivec4 aPart2;
layout(location = 13) in ivec4 aTri0;
layout(location = 14) in ivec2 aTri1;

layout(push_constant) uniform DrawPush {
  uint targetScale;
  uint hiMode;
  uint passFilter;
  uint pad;
  float canvasW;
  float canvasH;
} pc;

layout(location = 0) flat out ivec4 vState;
layout(location = 1) flat out ivec4 vColorBase;
layout(location = 2) flat out ivec4 vColorDelta;
layout(location = 3) flat out ivec4 vColorDelta2;
layout(location = 4) flat out ivec4 vUvBase;
layout(location = 5) flat out ivec4 vUvDelta;
layout(location = 6) flat out ivec4 vTex0;
layout(location = 7) flat out ivec4 vTex1;
layout(location = 8) flat out ivec4 vTex2;
layout(location = 9) flat out ivec4 vPart0;
layout(location = 10) flat out ivec4 vPart1;
layout(location = 11) flat out ivec4 vPart2;
layout(location = 12) flat out ivec4 vTri0;
layout(location = 13) flat out ivec2 vTri1;

void main() {
  gl_Position = vec4(aPos.x / pc.canvasW * 2.0 - 1.0,
                     aPos.y / pc.canvasH * 2.0 - 1.0,
                     0.0, 1.0);
  vState = aState;
  vColorBase = aColorBase;
  vColorDelta = aColorDelta;
  vColorDelta2 = aColorDelta2;
  vUvBase = aUvBase;
  vUvDelta = aUvDelta;
  vTex0 = aTex0;
  vTex1 = aTex1;
  vTex2 = aTex2;
  vPart0 = aPart0;
  vPart1 = aPart1;
  vPart2 = aPart2;
  vTri0 = aTri0;
  vTri1 = aTri1;
}
