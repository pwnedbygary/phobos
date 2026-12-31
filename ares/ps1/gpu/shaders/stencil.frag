//Mask-bit -> stencil sync pass. The render pass clears the stencil attachment to 0; pixels whose
//colour-attachment alpha is 1 pass and write 1 via the pipeline's REPLACE stencil op, pixels with
//alpha 0 are discarded and remain 0.
layout(set = 0, binding = 0) uniform sampler2D colorImage;

void main() {
  ivec2 p = ivec2(gl_FragCoord.xy);
  vec4 c = texelFetch(colorImage, p, 0);
  if(c.a < 0.5) discard;
}
