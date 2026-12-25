# The PSP's hardware renderers: Vulkan, then OpenGL

**Status (2026-10-09):** a Vulkan renderer drawing the owner's games with the GPU's own rasterizer, texture units
and blending, at the PSP's resolution, on Apple's M1 (MoltenVK) and the RP6's Adreno 740 (docs/psp-core.md, part
36). Since part 47 made the software renderer's seven threads faster, those are ahead of it at Native in the 3D
scenes on the RP6; it's ahead in the 2D ones there, and draws above 1x (below: "Speed"). On Turnip, the app's
driver on the RP6, the owner's scenes match the software renderer on 73-100% of pixels ("Accuracy"); the rest are
mostly a level or two apart from texel edges and rasterization. In the app and the desktop program since part 41
(Settings' "PSP Renderer", Software the default: "In Phobos"). Since part 44 it draws at 1 (exact) to 10 times the
PSP's resolution and presents on Android's window without reading back ("Upscaling", "Presenting"); since part 45
it blends in the shader where the GPU keeps rasterization order (Turnip), reading the frame buffer, so blending,
dithering, logic operations and write masks are the software renderer's to the bit ("Shader blending"); without
the order the GPU blends 8888 itself, close (part 49: "Without rasterization order"). Since part 53 it has two
modes, the owner's choice: accurate (all that) and fast, where the GPU transforms and lights 3D itself and blends with
its own units, very close and much faster than seven software threads in the 3D games ("Vulkan (fast)"). No OpenGL
yet ("The plan").

The owner's direction (2026-10-07): a hardware renderer as PPSSPP has one (the GPU's own rasterizer, texture units
and blending; shaders generated from the GE's state; upscaling), Vulkan first and OpenGL after. The software renderer
(`ares/psp/ge`) stays the exact one and the default. **PPSSPP's GPU backends (`GPU/Common`, `GPU/Vulkan`, `GPU/GLES`)
informed this design: how it splits drawing into a draw engine, a framebuffer manager and a texture cache, what it
keeps on the GPU, and which of the GE's features it approximates and how. None of PPSSPP's code is used, copied or
translated**; what's here is Phobos's own, written in the style of the rest of the core. (The HLE kernel's rule is
unchanged: clean room.)

## Before this: the compute prototype, and why the direction changed

Parts 34 and 35 (their branches) built a GPU renderer of another kind, after paraLLEl-RDP's idea for the N64: compute
shaders doing, for every pixel, exactly what the software renderer does (the same edge functions in 64 bits, every
float rounded as the host rounds it), so that the GPU drew the very same pixels. It did: 0 pixels apart from the
software renderer in random batches, pspsdk's samples and fifteen scenes of the owner's games, on the M1 and the
Adreno. But it was slow where it mattered. On the RP6 it drew the 3D scenes at 6 to 11.5 frames a second against the
seven-thread software renderer's 24 to 51: each pixel of a perspective triangle took hundreds of instructions of
exact arithmetic (the Adreno has no fused multiply-add to build it from cheaply, and the corrected divisions cost as
much again), and the shader was bound by latency and occupancy, which neither specializing it nor binning more finely
helped. Exactness on a GPU costs more than a phone's GPU has to give, and the owner wants full speed with room to
upscale. So the GPU renderers now do what PPSSPP's do: let the GPU draw as GPUs draw, and approximate what it can't do
as the PSP does. The compute work is committed on `cursor/psp-gpu-speed-2b67`; pieces of it are reused here (the
seam's idea, VRAM pages owned by the renderer and read back on demand, the lost device's fallback, the device setup,
the differential harness, now measuring closeness instead of identity).

## Where the GE hands over (`GE::Renderer`, `ge.hpp`)

The GE does everything up to the pixels just as it does for the software renderer, and hands the renderer each
primitive on the screen:
- `begin(ge, look, through, region)` once a PRIM (or a curved surface's run, which goes through PRIM's path): the
  primitive's settings, worked out by the GE (`Look`: the pixel pipeline's state, the texture and its decoded copy,
  the texture function), whether it's 2D, and the region it may draw in (the scissor, narrowed in 2D to where its
  vertices reach).
- `triangle(a, b, c)`: a triangle's corners on the screen, culled and clipped already, with their colors (lit),
  depth, fog, texture coordinates and their perspective divisor.
- `sprite(job)`: a sprite as the GE sets it up for its own drawing (`rectangle()`'s job): exactly the pixels it
  covers, and how its texture coordinates step across them, or, in 3D, how they follow the perspective.
- `point(at)`, and `line(job, pixels)`: a line as the pixels the GE's rule lights (`linePixels()`), each its own
  values.
- `submit()` (a list's end: hand what's recorded to the GPU, don't wait), `finish()` (every page the renderer owns
  put back in memory's VRAM), `written(page)` (someone changed a watched page), `forget()` (VRAM replaced whole: a
  state loaded, the power), and `holds(texture, rows, columns)` (below: "Render to texture").

With a renderer that's `ready()`, `draw.cpp` gives it the primitives instead of making jobs for the drawing threads;
when it isn't (the GPU lost), the software renderer draws. Nothing changes without a renderer.

## The vertex path: transform on the CPU

The vertices are read, skinned, morphed, transformed, lit, clipped at the near plane and culled by the GE's own code
(`transform.cpp`, `lighting.cpp`, `draw.cpp`), as for the software renderer: "software transform", in PPSSPP's terms.
That keeps one implementation of everything that decides where a vertex lands and what color it is (full of floating
point whose rounding the pictures depend on), keeps the two renderers from disagreeing about a vertex, and costs
little: setting primitives up was 6-19% of the GE thread in the heaviest scenes (part 30). The renderer then only
converts (`gpu.cpp`'s `vertex()`):
- **Position**: the screen position in the GE's own sixteenths of a pixel (`fixed()`), so the GPU rasterizes the very
  positions the GE would; depth 0-65535 passed through to the fragment shader (written as the GPU's depth, with the
  GE's depth range test done in the shader); in 3D, w (the clip w), so the GPU's interpolation follows the
  perspective. The GE samples at a pixel's middle, as GPUs do, and the GPU's sub-pixel precision (8 bits on both
  GPUs tested) is finer than the GE's 4.
- **Colors** (primary and specular), fog and depth blend without perspective (`noperspective`), as the GE's do;
  texture coordinates with it (u, v and q, so q-projected coordinates come out right), but straight in 2D.
- **Flat shading**: each corner takes the provoking (last) corner's colors.
- **The filter**: the GE chooses nearest or linear per primitive from how many texels a pixel covers; the renderer
  makes the same choice per triangle (`chooseFilter()`) and passes it as a flag.
- **2D sprites** cover exactly the pixels the GE's `rectangle()` covers (two triangles over the job's pixel
  rectangle), and their texture coordinates are not interpolated by the GPU: the fragment shader steps them as the GE
  steps them, from the job's first coordinate, step and starting sixteenth (`fma()` over the pixel's middle,
  `precise`), so a sprite's texels are the GE's, pixel for pixel. (Interpolated by the GPU they came out a texel apart
  in a grid across Liberty City Stories' text and HUD.) A sprite turned a quarter swaps the axes; a sprite whose fog
  differs from half to half is drawn as two.
- **3D sprites** have their corners at the pixel edges, with w and the texture coordinates times w set so that the
  GPU's perspective interpolation is the GE's straight lines in q and s across and t down (each corner's u, v and q
  taken through the GE's reciprocal of w and made 15-bit integers, as `spriteJob()` does: docs/psp-core.md, part 75),
  the GPU dividing by q with its own divide. Where q is 0 or below, the software renderer holds both coordinates at
  the texture's last texel, as the PSP does with nearest filtering; the fragment shader holds a triangle's (and fast
  mode's 3D vertex) coordinates there too, while a 3D sprite's corner there takes w = 1 and its own divide, which no
  game is known to draw.
- **Points and lines** are pixel-sized squares, each with its own values. An anti-aliased line's pixels come from
  `linePixels()` with their coverage for the alpha and the texel at their own middle (docs/psp-core.md, part 78), so
  the GPU draws them as the software renderer does without knowing of anti-aliasing; above 1x a textured one's square
  spreads its texture coordinates across it, each of the GPU's pixels taking the texel at its own place.

Consecutive primitives with the same settings go into one draw.

## Shaders generated from the GE's state, and their caches

One vertex shader and one fragment shader (`ares/psp/ge/gpu/shaders`, GLSL compiled to SPIR-V by `compile.sh`;
`shaders.hpp` keeps the SPIR-V and the sources' hash, and `tests/psp/run-tests.sh` checks it). The fragment shader
does the GE's pixel pipeline up to blending, in the GE's own whole numbers where it can (as `texture.cpp` and
`pixel.cpp` do it): the texel looked up with `texelFetch` and filtered as the GE filters (four texels weighed in
sixteenths, wrapped or clamped at the GE's sizes, not by the GPU's filtering) — except above 1x in fast mode, where a
decoded texture's linear filter is the GPU's own, while the picture the GPU holds is the GE's whole texture (one
filtered fetch a pixel, a step away from the GE's sixteenths, taken for a tile-based GPU's fill rate: part 134); 1x,
the accurate mode, a copy of a frame buffer and a picture a decode holds short keep the GE's exactly —, the texture
function (doubled, with or without alpha), specular shine, the alpha test, fog and the color test; then the parts of
blending that depend on the
pixel alone, dithering and the frame buffer's format where the GPU won't blend after, and the logic operations the GPU
can't do.

`shaders.hpp` is what **glslang 16.6.0** compiles the GLSL to, byte for byte (Homebrew's build and Khronos's release
alike). The tests' check compares the sources' hash everywhere, but compiles again only where a glslang is installed.
CI's PSP Shaders workflow (`.github/scripts/check-psp-shaders.sh`) installs Khronos's 16.6.0, checked by its SHA-256,
compiles everything again and compares, and validates each module in `shaders.hpp` for Vulkan 1.0 with spirv-val; it
fails without that glslang. Another glslang is a toolchain change: `shaders.hpp` made with it, and the version moved
in the same change wherever it's pinned (the script's default, the workflow's version and archive SHA-256, and this
line).

Every choice the GE's state makes there is a **specialization constant** (15: texturing, the texture function, the
alpha and color tests' comparisons, fog, the depth range test, clear mode, the source and destination factors'
parts, the alpha written, dithering, the format to narrow to, the logic operation, clamping, and a texture's 16-bit
format when it's a frame buffer's; 18 since shader blending's reading and its operation (part 45) and the source
term (part 49); and 21 since fast mode's GPU filtering above 1x (part 134)). So each mix of settings a game uses is a
shader of its own, compiled by the driver without what it doesn't use: generated shaders, made by the driver from one source rather than by writing GLSL text
at run time as PPSSPP does. The per-draw values (references, masks, colors, the dither matrix, the texture's size)
are push constants.

A **pipeline** is keyed by the 32-byte `Pipeline` struct: the constants, and what the GPU's fixed stages are set to
(blend factors and operation, color write mask, depth test and write, stencil test and operations, the GPU's own
logic operation). The backend makes each once, through a Vulkan pipeline cache, and keeps it (a game uses a few dozen:
7 in Peace Walker's title, 45 in Midnight Club 3's race). The stencil masks and reference, the blend constant, the
viewport and scissor are dynamic state, so they don't multiply pipelines. Pipelines made are kept for the session,
and since part 54 between sessions too: System's option "Pipeline Cache" names a host file (the app's is
`psp_vulkan_pipeline_cache.bin` in its Vulkan cache folder, beside the N64's, or the saves folder), whose data the
next `GPU::vulkan()` hands the driver as its cache's first data. `Backend::pipelineData()` gives the driver's data
after a header of our own (vulkan.cpp's `Kept`: the device, the driver's version and cache UUID, a 64-bit or 32-bit
build, the data's size and CRC-32), and only data whose header is this device's and driver's, and whose CRC holds,
reaches the driver (some drivers crash on data they ought to refuse: a file cut short, damaged by a power cut, or a
driver updated under it is left out). A renderer that took a kept cache and then fails its start-up check is made
again without it, the file let go of; a driver refusing the data gets a cache of none. `System::keepPipelines()`
writes the file where pipelines were made since (beside it, then renamed over it): as a game ends, every 600 frames,
and as the renderer is let go of; the same size again is the same pipelines, and past 32 MB (every game's in one
file) it's let go of for the next session to start afresh. A second session's pipelines are made in about a
millisecond on Turnip and 8-24 ms on Qualcomm's driver, instead of seconds (part 54: "Speed").

A GPU without dual-source blending gets the fragment shader built without its second output (`SINGLE`), and the
factors it needs approximated (below).

## Frame buffers on the GPU ("targets")

Each frame buffer the GE draws into (its address, row width and format) is a **target** on the GPU: an 8888 color
picture as wide as the row and as tall as fits in VRAM (at most 512 rows), and a depth and stencil picture (32-bit
float depth with 8-bit stencil, or 24-bit depth where that's all there is), drawn in one render pass. The PSP's
stencil is its frame buffer's alpha (none in 5650), so the GPU's stencil holds it, and the color's alpha follows it
where the renderer knows what's written; where a PRIM changes the stencil without it, the color's alpha is set from
the stencil before anything reads it (part 93: "Stencil", below).

**Frame buffers side by side** (part 65): a frame buffer is part of the target of its row width and format that starts
where its page does, where a page holds whole rows (rows whose bytes divide 4,096, from VRAM's start), else where its
own row does, at a row and column of it; its dithering starts at its own first row (`Push::origin`; its columns start on
16 bytes, a whole number of the matrix's four). God of War draws its effects into four 5650 frame buffers 64 pixels wide
side by side in rows of 1,024 pixels, and 8888 ones side by side in rows of 512: one target each way, so drawing into
one after another, or a texture read across them, puts nothing back. A PRIM reaching past the rows' end (where the PSP's
addresses run on into the next row) or the last row, or one drawn with its depth buffer, keeps a target of its own.

**Filled from memory.** Before a target is first drawn into, the rows a PRIM reaches are filled from memory's VRAM:
the pixels widened to 8888, the stencil from their alpha, the depth from the depth buffer's bytes, in the order the GE
keeps them for the target's format (part 96: as VRAM's second copy shows them for a 16-bit frame buffer, as the fourth
does for an 8888 one; `Memory::depthCopy()`). Its bytes are then watched (`Memory::watch()`): whoever changes them
(the CPU, a block transfer, a texture upload, another target's pixels put back) makes it stale, and its colors and
stencil are filled afresh before it's next drawn into. The depth buffer's bytes are watched too, through that copy as
the GE sees them, but on their own: a change there (the CPU clearing depth, a block transfer, the software renderer's
drawing, another target's pixels drawn there) has the rows it may be in (all of each 16 KiB it touches, which the
copy rearranges) filled again from memory, and the rest of the GPU's depth kept; a change to the colors leaves the
GPU's depth alone; and a PRIM with another depth buffer than the target's last fills it afresh. The rows changed are
filled before the next PRIM that tests or writes depth, not before one that doesn't (part 83: Darkstalkers' CPU writes
beside its depth buffer between its 2D PRIMs, 90 fills a frame). Depth filled from memory (the target's new rows and
those memory changed, and those memory changed of a target it takes depth from: all of each 16 KiB they reach) from
bytes other targets have drawn on the GPU since the last finish, as colors, is what a finish then the fill would leave
(part 96: the Kurohyou games draw their pre-rendered depth into the depth buffer's memory as a 5650 frame buffer,
WipEout Pure tests its HUD against the bloom it draws there, a dozen games draw their post-processing there): their
pixels moved into the depth on the GPU (`moveIntoDepth()`, called by `fill()`: a Move into the depth, move.frag's DEPTH
build over the rectangle filled, each depth the two bytes of the other's pixel at the depth's bytes, in the copy's
order, narrowed as a read back for memory narrows it), whether the PRIM reads them or not, so a later one that finds
those rows filled reads them current too. A PRIM drawing again in those pages has the depths over them filled again,
though memory heard of its rectangle before (`own()`, `depthSources`). Where the rows filled take pages the target
filled drew in itself as well as another's (its own pixels don't go into its own depth), the renderer finishes first
(`begin()`, `depthMovable()`, counted in `Statistics::depthFinishes`) and the depth is filled from memory, which has
both then; where they take its own pages alone, nothing is finished, and the depth there is memory's as it is (part
96's "Still not done"). Where the GPU can't move them at all (`Backend::depthMoves`: no such pipeline, or the start-up
check fails it, and System checks again without, saying so in one line), it finishes first only where the PRIM's
depth test reads what's filled: not a clear's, nor a test always or never true, nor one its depths decide, and in
the rows its pixels can be in (a 3D PRIM's vertices on the screen, `GE::reachedBy()` through `Renderer::begin()`,
asked only then); the rest is filled from memory as it is, master's stale depth for a later PRIM that finds it
filled. A finish for every such fill had the dozen games that draw their post-processing over their depth buffer
wait one to three times a frame (part 96: Dirt 2 at 181 finishes in 60 frames, master 2).
Where the moves put pixels in every depth filled (each 16 KiB the rows reach all one other target's pages and its
drawn rectangle's full rows over them), nothing is taken from memory first (`depthCovered()`,
`Statistics::depthsCovered`): without that, WipEout's HUD target filled its depth's rows from memory on the CPU each
frame, every depth then moved over.
IL-2 Sturmovik draws its bloom each frame in the 16 KiB that holds its depth buffer's 273rd row: the fills of that row
take the bloom's pixels, and its 3D, whose scissor reaches row 272 (its other frame buffer's first), tests the bloom
there (in fast mode that row was tested against the bloom memory had at the last finish).

**A depth buffer drawn with two frame buffers** (part 90): on the PSP the depth buffer is memory, whichever frame buffer
it's drawn with, where each target's depth is its own on the GPU. So a target's depth says which depth it holds (the
serial of the last PRIM that wrote depth there, `Target::depthAt`, 0 for memory's), and before a PRIM that tests or
writes depth draws into a target, the newer depth of another target over the same depth buffer (address and row
width) is copied into its depth on the GPU (`takeDepth()`, `Command::Depth`: the depth aspect alone, the stencil being
each frame buffer's own; since part 102 from image to image where the device's copy of the depth alone is found at
start to leave the stencil, `depthAloneProbe()`, else through the run's staging buffer: MoltenVK's and lavapipe's take
it too), for the rows and columns that one has, its changes from memory filled first (where it's a
narrower frame buffer, this one's columns past it are left as they'd be without it). Hammerin' Hero and Jeanne d'Arc
draw their scene into the screen's frame buffer, then their characters into a frame buffer of their own, cleared
without its depth, tested against the scene's; Colin McRae Rally's terrain shadows are drawn so too. The same memory as
depth buffers of other row widths isn't taken across. A double-buffered game that clears depth each frame takes the
other screen's depth into the one it clears first (a copy of a frame's depth, and the clear over it). Between an 8888
frame buffer and a 16-bit one, which read the depth buffer's bytes in two orders (part 96: Twisted Metal draws small
5551 frame buffers against its 8888 scene's depth), the depth is placed by runs: the two orders move 32-byte pieces
whole, so each run of 16 of the target's depths is 16 of the other's, those its order puts at the same bytes
(`Command::runs`, the backend's copy taking each run from the other's depth and placing
it, down as many rows as move alike; 32 runs for a depth buffer 512 wide, the buffer holding the target's columns
alone). Where a run's bytes lie past what the other holds (a depth buffer not on 32 bytes,
rows past its), the depth goes through memory instead: put there in its frame buffer's order (`putDepth()`, below)
and filled into the other in that one's, a wait.

**What the GPU doesn't draw.** A PRIM the renderer can't take is drawn by the software renderer instead, once the
renderer has put back what it drew (`begin()` says so): no target for its frame buffer (the GPU out of room), rows
past the target's (a frame buffer near VRAM's end whose drawing runs past it, where the PSP's addresses run round to
VRAM's start, or past 512 rows), a lost GPU, or a texture the GE reads from memory as it draws (none decoded, which
the GPU can't sample). Columns past a row's end are cut at the row, as before. Such a PRIM is drawn at once, never
left in the drawing threads' batch (part 65): the GPU would fill its target from memory before the batch drew there,
and the batch's settle gives every busy page back to the CPU, the GPU's too.

**Owned until needed.** What's drawn stays on the GPU. VRAM's pages under the pixels drawn are the renderer's: busy
(`Memory::busyPages`), exactly as the drawing threads' batches make them, so anyone touching one (the CPU, the
display, a texture decode, a block transfer, a save state) first has the renderer `finish()`: everything drawn is
waited for, each target's drawn rectangle read back, narrowed to its format (the stencil as alpha) and put into
memory's VRAM, and the pages are memory's again. Only the pages the target owns are put back (part 63): its rectangle
spans its PRIMs since the last finish, and a page between two far apart wasn't busy, so the CPU's bytes written there,
or another frame buffer's drawn there, are newer than its pixels. Decoded textures and the recompiler hear of the
change when the pages are first owned, as they do of the software renderer's drawing. The depth buffer isn't read back
by a finish (the GPU's depth stays the GPU's; a game that reads depth with the CPU sees what memory had, and so does a
PRIM the software renderer draws, above): PPSSPP makes the same choice by default, and it's on the list below. But a
texture read through VRAM's second or fourth copy (part 90: `holds()`) over a depth buffer whose newest depth is the
GPU's has that depth put into memory first (`putDepth()`: a read back of the depth alone, each pixel's as the GE's
16-bit depth, written in the order of the copy the target's format has; a wait, but once until more depth is drawn,
`Target::depthKept`), and the GE decodes it from there: Cars Race-O-Rama takes its race's depth through a palette into
the alpha its sky is blended by, Kurohyou its depth into its depth of field. Pixels other targets drew in the
texture's bytes, which its decoding waits for, are put in memory first (a finish, the same as that wait), then the
depth over them: where they're newer than the depth, its rows memory changed are filled with them before it's put.
So a load (`Memory::read()`: the CPU's,
an HLE function's) through VRAM's second or fourth copy, the views the GE keeps its depth buffer in, doesn't finish
the renderer (part 68:
`Memory::vramDrawnOver`'s `depthLoad`): finishing couldn't give it the GPU's depth, only the colors of a frame buffer
drawn over the same bytes. (Stores, and copies in or out through those views, still finish.) WipEout reads its depth
buffer at the screen's middle and a few more points as it draws, where its bloom's buffers are: one finish a frame,
and its pixels read back, for the colors of the bloom of the frame before.

**Bytes beside the pixels.** A page is 4 KiB, two rows of a 512-wide 8888 frame buffer, and games keep their own bytes
in the same pages: Brave Story keeps its display list in the 32 unused columns right of its 480-pixel picture, and
writes and runs it every frame. So busy pages are asked about to the byte (`Memory::vramDrawnOver`, the GE's
`drawnOver()`): memory finishes the renderer only for bytes the GPU drew over since its last finish (each target's drawn
rectangle, row by row), and reaches the rest at once. A change to such bytes (`Memory::changed()` while pages are busy)
is kept by the target over them (`beside`, 16 ranges, more as below), which takes them from memory again before it draws
over them, shows them, moves them or lends them as a texture (part 65: those ranges filled from memory, not the target
afresh after a finish), and after its next finish; so are a page's bytes written while the target hadn't drawn in it.
Past 16 ranges (part 83) they're kept all the same, and all of them filled before the target is next drawn into, shown,
lent or moved from (`Target::besideFull`; not inside memory's notice of the change, where a fill would watch pages again
in the middle of memory's going through them), as one rectangle round them where they're many or close together and it
reaches none of the target's drawn pixels; past 256 the target is filled afresh. (Taken together as one range, before,
they reached the pixels and the target went stale, a finish: Brave Story writes its list in 24 pieces.) Each page's
owner is asked (part 65), its answer kept until something is drawn or owned afresh: God of War's GE reads 700,000
vertices a frame from pages the GPU has drawn in. (The drawing threads' busy pages stay whole pages: their batches draw
anywhere in them.) Brave Story's title, on the M1: 53 frames a second before, 90-96 after (the software renderer: 178),
its waits for the GPU from 26,000 to 5,700 in 2,400 frames. What's left are textures sampled across two targets (its
bloom passes), which the renderer can't lend (below), and the uploads that follow.

**Two targets over the same pages** (a frame buffer drawn as 5650 then 8888, or a smaller buffer inside a larger one):
before a PRIM draws into, or fills, rows whose pages another target owns, the other's pixels there go into its target
on the GPU where the rows are the same bytes (part 65: the same row width in bytes, pages of whole rows, rows starting
at the same byte; `move()`, `move.frag`), as a finish and a fill from memory would leave them, any format into any, at
any scale; elsewhere the renderer finishes first, so memory has the other's pixels, and the target is filled from them.
Since part 83 the rows needn't be the same width: where both targets' pages hold whole rows of each, each starting a
row, a move covers whole rows of the target and `move.frag` gives each pixel the source's pixel at its bytes (where
they're inside the source's rectangle, else it's left), so a frame buffer drawn as 480 pixels wide and then as 256
over the same memory moves on the GPU. Colin McRae Rally 2005 Plus draws its 5551 picture's memory as a 256-pixel
frame buffer for its effects, Dirt 2 a 128-pixel 5551 one's as a 64-pixel 4444 one, Brave Story a 256-pixel 8888
one's as a 128-pixel one: each was a finish (Colin McRae's race two a frame, five read backs). Into a target that keeps
a stencil, such moves are taken only where the shader gives the stencil with the colors (`Backend::moveExport`): the
per-bit draws would lose the stencil of the pixels they don't reach.
A move draws the colors and the stencil in one draw where a shader can give the stencil (part 67:
`VK_EXT_shader_stencil_export`, `move.frag`'s EXPORT build), else the colors and then the stencil's bits a draw each,
only those the target's format keeps (one for 5551, four for 4444, eight for 8888; `stencilBits()`); a 5650 target has
no stencil, which no draw tests and which read backs and moves leave out, so moves into it leave it and moves from it
don't take it. The source's stencils go through the staging buffer in one copy, all their rows, each pixel's middle
row then taken from there (MoltenVK records each copy region as a blit of its own, on the CPU: a region a row cost
WipEout's two moves into the depth a frame more than their draws). A move's render pass covers its rectangle alone,
as an upload's does, everything it clears and draws being inside it, and its images change layout in three barriers
(`transitions()`), where a barrier an image had GTA Chinatown Wars' one move a frame waiting 0.3 ms more on the M1
(part 96).

**Submitting.** What's recorded is handed to the GPU every 128 commands, at a list's end once 32 commands are
recorded (`submit()`; part 52: WipEout Pure ends 209 lists a frame, each a `vkQueueSubmit` and a wait for the slot
a few runs before), and with each frame shown or finished, not waited for, so the GPU draws while the CPU emulates;
and within a PRIM once it has 262,144 vertices (a long line costs six for each pixel it lights), so no PRIM's
recording grows without bound. The backend has eight slots (three before part 53), each with its own command
buffer, fence and staging memory (vertices, uploads), used round, and at most two frames in flight: a run that shows
a frame waits first for the run that showed the one before the last. Only `finish()` waits for everything.

**Telling memory of the GPU's drawing** (part 52): `own()` tells memory (`Memory::changed()`: the recompiler and the
decoded textures, through all four of VRAM's copies) of a PRIM's rectangle only where it isn't inside one told of
since the target's last finish (`Target::told`, at most 8), its pages still busy: a copy of bytes the GPU has drawn
over can only be made after a finish, so no one has those bytes yet. A 3D game's PRIMs each reach the whole scissor
rectangle; told at every PRIM, that was 2.7 ms a frame of Midnight Club 3's race on the RP6.

**Block transfers** go through memory for now: a transfer reading pages the renderer has drawn in finishes it first,
then copies in memory. What it writes whole over the GPU's pixels is memory's at once (part 65: `overwritten()`,
`Target::dead`): not put back, and filled again from memory before a PRIM draws over it or it's copied, shown or moved,
so the write waits for nothing (God of War streams textures and palettes over rows of its frame buffers). The CPU's
stores likewise (`Memory::vramStoring`: Liberty City Stories writes a display list over a picture the GPU drew, which
the GE then reads); a store or a transfer over part of a pixel finishes first. Transfers between targets on the GPU
are on the list below.

### Render to texture

A game that draws into a frame buffer and then samples it as a texture (reflections, shadows, blurs, the screen
shrunk into a menu) would otherwise make the renderer finish every time: the texture's pages are busy, so decoding
them waits for the read back. Instead, before decoding, the GE asks the renderer whether it `holds()` the texture:
its pages are all one target's (the newest pixels on the GPU), its format is the frame buffer's own (5650, 5551, 4444
or 8888, not swizzled) or palette indices of as many bits (below), its row width is the target's, and it starts
inside the target. Then
the GE doesn't decode it, and the renderer copies the part of the target the texture covers into a texture of its own
on the GPU, in order with the draws, for the PRIM to sample. One copy is kept for each target and place (part 65; for
each size before), serving the PRIMs that take as much of it or less, each held to what it takes (the vertices'
`GPU::Vertex::taken()`, so that PRIMs taking more or less of one copy are one draw: part 92), and
made again to the next power of two for one that takes more (God of War draws a picture back over the screen in 272
tiles a time, each reaching further); it's taken again where the target has changed since; the draws before sample it
as it was, as the GPU runs the commands in order. Taken again from the same place, only the part of the target changed
since is copied, into its place in the copy (part 63): each target gathers the rectangle its pixels changed in (those
with one of the GPU's samples inside a PRIM's corners' extent, a 64th of a pixel more each way, inside its scissor:
part 65's, where part 63 took a pixel more each way; a mesh's whole scissor; rows filled from memory), which its copies
hear of as one is taken. Killzone's menu blurs a strip in the 32 unused columns right of its picture
back and forth, each 3D PRIM drawing half the strip from the other half of the frame buffer it draws into, 1,100 times
a frame: each was a copy of the whole 512x512 picture, now of the strip's half. At most 32 are kept, the one unused
longest let go for another, and one unused for 16,384 PRIMs goes too, so a game that samples its frame buffer from a
place that moves each frame doesn't fill the GPU's memory or its descriptor sets. The shader reads a 16-bit target's
texels as its format keeps them (the GPU's 8888 narrowed and widened again), as the GE would read them from memory.

**Palette indices** (part 83): a CLUT16 texture over a 16-bit target and a CLUT32 one over an 8888 target, whose
index's bits (CLUT_FORMAT's mask at its shift) are the colors', not the stencil's (which the GPU's copy of the colors
doesn't keep exactly), are the same copy, its texels the indices: `draw.frag` (`INDEXED`) takes each fetch's index
from the texel's bits in the target's format, applies the shift, mask and offset as texture.cpp's `texelFrom()` does,
and looks the entry up in the palette on the GPU: a picture of 256 rows of 512 entries (`makePalette()`), a row for each
palette the GE has had (found again by the GE's palette hash and its bytes, at most 192 kept, the one unused longest
let go), a 16-bit palette's entries widened as texels are, set 1's second binding. Death Jr. II takes each strip of its
picture through a palette of its own.

**What a PRIM takes** (part 83): the GE gives `holds()` the rectangle of texels the PRIM may take, from its vertices'
u and v (2D two texels round them, a sprite's more by 0.6 of its step, as its GPU quads cover whole pixels and reach
past the GE's middles above 1x; 3D triangles' where they're the vertices' own coordinates, scaled and offset as
`transform()` maps them: the texels the GPU's filter takes between them, its weights in sixteenths, with 2^-13 of the
coordinates for the GE's 15-bit fractions; a 3D sprite's or line's, whose pixels may lie past its corners, the whole
texture), held inside the texture where it's held there, and worked out only where it's needed (once the renderer
holds the texture, or in accurate mode to know whether rows may be held, below). A copy is copied again only where
the target's changes since meet that rectangle; elsewhere the PRIM takes it as it is, the changes kept for one that
reads them. Killzone's menus blur a strip right of the picture, 800
3D quads a frame each reading one half of it while writing the other: a copy (an ended render pass, a copy, a pass
begun) for each, now for each turn from one half to the other, 817 a frame to 456.

The GE tells the renderer how many of the texture's rows and columns a 2D PRIM can reach, so a texture declared
larger than the picture in it is copied only as far as it's used: for 2D sprites exactly those their pixels take
texels from (draw.cpp's `spriteReach()`, part 47's, the filter's second texel left out where its weight is 0), else
from the vertices' coordinates. `draw.frag` holds every fetch inside the picture on the GPU, so a weight-0 texel past
the copy finds the copy's last row, times 0. Midnight Club 3's bloom samples its 480x272 frame buffer as a texture
512 rows tall whose last rows are other frame buffers': taken from the vertices, the copy reached those, which
`holds()` refuses, and the GPU finished every frame to decode it from memory (part 52: 300 finishes in 300 frames,
then 5). Where that isn't known (3D), a texture wider than the target's row has only the columns inside the
row copied; on the PSP the columns past it are the next rows' first pixels, so such a texture is approximate past the
row (Midnight Club 3 declares 256-wide textures over 64-pixel frame buffers, and samples only the 64). Rows of the
target the GPU hasn't drawn are filled from memory before the copy.

In Midnight Club 3's race this took the render passes from 82 a frame to 12-16 and the GPU's wait from 15.9 ms to
1.6-2 ms a frame (M1).

**Where the rows aren't known** (part 83: a 3D PRIM's, as `holds()` has them, or a 2D one's whose coordinates may repeat
round), rows past those a texture's frame buffer has are held at the last of them (`holdable()`): in fast mode, and in
accurate mode only where the texels the PRIM may take stop before them, which leaves the picture exact. A texture
declared past VRAM's end has its rows inside VRAM copied, those past held (on the PSP they'd be VRAM's first rows);
Castlevania samples the frame buffer at 0x154000 as 512 rows for its background blur, and refused, the software renderer
drew the blur against memory's depth, which isn't the GPU's, and none of it showed. A texture whose rows run on into
another frame buffer's pages that can't be its second part (another row width or format) has only the rows before them
copied, the rest held at the last: Death Jr. II's palette passes take its 272-row picture as 512 rows, which run on into
its bloom's frame buffers. And one the renderer doesn't hold whose first rows are memory's, running on into a frame
buffer the GPU is drawing, is decoded by the GE only as far as that frame buffer's first page (`memoryRows()`), not
finished for: Death Jr. II's bloom, after the CPU has read its picture back, samples it into the smaller frame buffer
below. A PRIM taking those rows would find the last row held (the PSP's would be the other frame buffer's bytes), which
fast mode allows: Death Jr. II's palette passes reach the frame buffer below by their corners, at a weight of 0, and in
accurate mode they're decoded from memory again, a finish each.

**A texture running into the frame buffer below** (part 63): its pages one target's and then, from a page on,
another's, of the same row width and format, which begins on a row of the first, the first owning none of the second's
pages (whose newest pixels would be its own then): copied in two parts, each from its own target, the rows from the
second's address on from its first rows. Both targets' changes reach the copy (part 121): the second's in the copy's
`nextDirty`, in its own pixels, so the copy serves the PRIMs after it while neither target has changed where they read
(the first's changes as for any other copy), and is taken whole again once either has. Before part 121 it was taken
again for every PRIM that sampled it: God of War's 272 tiles, each sampling the picture it shrank the screen into —
which lies in two frame buffers — made 663.6 copies and 250.7 render passes a frame, and 8.0 copies and 20.5 passes
  after.
Midnight Club 3's menu samples its frame buffer at VRAM 0 as a texture 512 rows tall, and its filter reaches row 272,
the next frame buffer's first, which the PRIM is drawing into: refused, it was decoded from memory, a finish every
frame. The texture is the GPU's copy of each target's pixels as they were before the PRIM, as for any texture a PRIM
draws over. Part 65 moved the other targets' pixels in a texture's pages into its own target first (God of War's 272
tiles then take one copy kept, where two parts, not kept, were 12,000 copies a frame); part 67 leaves out a move of
pages the PRIM itself draws in, which its own drawing would move back (Midnight Club 3's), taking those in two parts,
and moves only where two parts can't be had (`holds()`, `take()`).

## The texture cache

The GE already keeps decoded copies of the textures it samples (`texture.cpp`: 8888, the palette applied, unswizzled,
DXT decoded, watched for changes, and decoded again when their bytes or palette change). The renderer puts each on the
GPU once and keeps it while the GE keeps the copy (a weak pointer: once the GE lets it go, the renderer drops its copy
at the next submit or finish), and again when the GE's copy grows more rows. So texture decoding stays one piece of
CPU code for both renderers, and its caching and invalidation are the GE's, measured since part 24. Textures from
render targets are the copies above. A new texture's texels go straight from the GE's copy into the next run's
staging buffer, the copy kept alive till then (a decoded copy never changes: decoded again, it's another), not
copied into the texture first (part 63: the copies' fresh pages cost the emulation thread 0.8 ms a frame of the
kernel's where a game decodes 8 textures a frame). A texture let go of is kept, once the runs that used it are done, for
the next texture of its size (part 83: `spareTextures`, at most 16 and 32 MiB): a movie made a picture, its memory,
view and descriptor set for every frame, and destroyed them after, each a call into the driver's kernel on Android.

**Written beside** (part 52): a decoded texture whose page is written isn't thrown away at once. It keeps a copy of
the bytes it was decoded from (where they're side by side in the host's memory and no more than its texels), and
before it's next drawn with those bytes are compared: kept, watched again, where they're the same (the write was
beside it in the same 4 KiB, or wrote the same bytes); decoded afresh where they aren't, or where the PRIM takes fewer
rows than it has. A decode depends only on those bytes, the key and the palette, so it's exact (the software
renderer's pictures and state are unchanged). Midnight Club 3's race decoded 25 RAM textures again every frame (8,249
textures in 300 frames, the GPU making and destroying an image for each): 520 now.

Not yet: decoding on the GPU (palettes and swizzling in a shader) for textures in memory. Palette indices in a target
are looked up on the GPU since part 83 (above); a swizzled or 4- and 8-bit one still finishes.

## Depth, stencil, blending and logic operations

What the GPU does with the GPU's own units, and how near the PSP it comes:
- **Depth test and write**: the GPU's, on the GE's 16-bit depth (0-65535) kept as a float; the comparisons are the
  GE's, and the depth range test (MIN_Z, MAX_Z) is done in the shader. Clear mode writes depth where the GE does.
  Since part 83 the shader writes the depth as the GE's whole number (the interpolated depth rounded down), in
  65,536ths, as memory's depths are filled (`copy.frag`, the 1x upload: the same floats, and the same 24-bit values
  on a GPU that rounds to nearest, as Vulkan asks), wherever the depth test or write depends on it, so two surfaces at
  one GE depth meet as the GE's do: Daxter draws its shadow twice over the floor with "at most", and with float depths
  a little apart on the GPU the second layer didn't darken it again. That's `draw.frag`'s `DEPTHS` build: a shader
  that writes the depth may keep a GPU from testing it before the shader runs, so the other pipelines take the build
  without the write. Since part 102 the build declares the depth it writes never above the depth rasterized
  (`depth_less`), where the device clamps depth and the PRIM's corners' depths are the GE's 0-65535 (every 3D one's,
  held; a 2D one's past them takes another pipeline: `Pipeline::outside`): those pipelines rasterize the depth a step
  and a half above the GE's, (z + 1.5) / 65536.5 (`draw.vert`'s and `transform.vert`'s `ABOVE`), so the whole number
  written lies a step below it at least while the GPU's depth and the one interpolated beside it part by less than a
  step (a float's step at 65535 is about 1/256 of one), and a GPU that takes the declaration may still reject before
  the shader runs a fragment a greater or greater-or-equal test fails (Metal does, Turnip in part; Qualcomm's driver
  doesn't). Elsewhere the build is undeclared (its `DepthLess` taken out of the SPIR-V at start, `GPU::undeclared()`:
  the build before part 102, word for word) and the depth rasterized at the GE's, as before (`ABOVE` off): past
  0-65535 in 2D a float's own step reaches a whole one at ten million (a quad with corners near ten million lost a
  pixel of a greater-or-equal redraw on MoltenVK with the declaration), and devices without clamping are left out by
  caution, the margin fitting there too (at most (65535 + 1.5) / 65536.5, 1.0 exactly) but no such device having run
  those pipelines. No "never below" for less and less-or-equal tests: it would need a 3D corner's depth rasterized
  below 0 (the whole number at depth 0 is 0), where MoltenVK moves the depth interpolated beside it, and held at 0 it
  isn't true (part 102).
- **Stencil**: the GPU's 8-bit stencil, with the GE's comparison, reference, masks and operations (keep, zero,
  replace, invert, increment and decrement clamped). The alpha written to the color follows the stencil where the pass
  operation's result is known in advance (replace, zero), so blending by the frame buffer's alpha reads it; the
  stencil itself is what's read back as the alpha. Where a PRIM changes the stencil and not the color's alpha (a
  fail or depth-fail operation that can happen, an increment, decrement or invert, a write mask keeping some of the
  stencil's bits, or the GPU's own logic operation, under which the color's alpha isn't written: Vulkan's takes the
  alpha too, where the GE's leaves the stencil out), its target notes the rectangle (`Target::lags`), and before a
  PRIM blends by the frame buffer's alpha there (the GE's factors, so shader blending too) or a copy of the target is
  taken over it for a PRIM whose pixels use the copy's alpha (render to texture: not through a palette, nor without
  the texel's alpha, nor without the alpha test or blending by the source's alpha), the color's alpha there is set
  from the stencil on the GPU (`catchAlpha()`, `Command::Alpha`: in a render pass over the rectangle alone,
  `copy.frag`'s `ALPHA` build adding, for each bit of the stencil a read back takes, the alpha it reads as, where the
  stencil test finds it, after a draw making it 0). Part 93: MX vs. ATV Untamed zeroes its race's alpha by a
  depth-fail operation behind its hills before blending the sky in by it. A 16-bit frame buffer's stencil is held as
  the GE reads it (part
  68): a 5551 one's bit as 0 or 255, a 4444 one's four bits twice over, as fills and moves put it there, and so do
  clear mode's alpha (a triangle's last corner's for all of it, a sprite's, a point's, each pixel's of a line), a
  replace's reference and MASK_ALPHA's bits (each kept bit with its copies); where a replace's
  comparison takes bits the format doesn't keep, a 5551 one's is made on its top bit against the kept reference
  (the same at 0 and 255), and a 4444 one's stays the GE's, its replace then writing all eight bits. On a 5551 one
  (part 90) increment is a replace of 255 and decrement a zero, as the PSP fills and empties its bit, and a replace
  of 0 a zero, so one reference serves them all and the color's alpha follows the pass's; increment and decrement
  still step a 4444 one's stencil by one, where the PSP's steps it by 16. MASK_ALPHA keeping every bit a 16-bit one's
  stencil has leaves the color's alpha too (part 90). A 5650 frame buffer has none, which the GE's test reads as 0: a
  test failing against 0 drops every pixel (a never-passing test on the GPU), one passing is no test.
- **Write masks**: per channel, where a channel's mask is all or nothing (as games use them); the GPU has no bitwise
  color mask, so a partial mask writes the whole channel.
- **Blending**: the GE's factors map onto the GPU's: the frame buffer's color or alpha as the GPU's destination
  factors; factors from the pixel's own color or alpha, doubled alphas and BLEND_FIXED_A applied in the shader to the
  source; the destination's factor from the pixel (its color, alpha, doubled) carried in the shader's second output
  (dual-source blending), and without that, the GPU's own source factors where they're the same; BLEND_FIXED_B as the
  blend constant. A pipeline that writes no color is made without blending and without a dual-source factor, which
  changes no pixel. In Midnight Club: L.A. Remix, Qualcomm's own driver (the RP6's) lost the GPU drawing one made
  with both. Minimum and maximum are the GPU's; the absolute difference is approximated by the maximum. The
  difference from the PSP: the PSP multiplies each term in whole numbers and truncates it (`(2s+1)(2f+1) >> 10`),
  then adds, while the GPU rounds the sum, so blended pixels were often a level apart; since part 49 the shader
  gives the GPU the source term as the PSP makes it, nudged a quarter of a step (`TERM`), and most of them are the
  PSP's ("Without rasterization order").
- **Dithering**: done in the shader where the GPU doesn't blend after (and with the color narrowed to the frame
  buffer's 16-bit format there, as the PSP narrows it). Where the GPU blends, the PSP's dither (which comes after the
  blend) goes into the source term the shader hands the GPU (part 83, `TERM` below), so the sum carries it.
- **16-bit frame buffers** are 8888 on the GPU: unblended draws are narrowed in the shader, so they're exact; blended
  ones keep 8 bits until they're read back, where the PSP keeps 5 or 6 between draws.
- **Logic operations**: the GPU's own where it has them (Vulkan's `logicOp`, which the Adreno has and MoltenVK
  doesn't); without, clear, set and invert are done in the shader, "keep the destination" by the write mask, and
  "inverted destination" by a blend; the rest are drawn as copy.
- **Color test, alpha test, fog, texture functions**: in the shader, exact.

That's the fixed-function way, still what a backend that can't read the frame buffer does. Vulkan's now reads it
(part 45, "Shader blending" below): blending, dithering after it, logic operations, partial write masks and the
16-bit formats are pixel.cpp's arithmetic there, and the differences above are gone for those draws. Every blend
reads where the GPU keeps rasterization order; without it (part 49) only what the GPU can't come close to does, and
on Qualcomm's own driver nothing.

## Upscaling (part 44)

The option is "Resolution" (`psp.hpp`'s `option()`, read as a game loads): 1, the PSP's own and the default, to 10
times it. The app's Settings has "PSP Resolution" (Native, 2x to 10x) under the renderer and the desktop's menu
"PSP resolution (Vulkan)" (`psp.resolution`). The software renderer ignores it. Native is the exact mode: a scale of
1 runs exactly the code part 41 ran, with no extra copies or filters.

At a scale N (`Backend::scale`), each of the PSP's pixels is N x N of the GPU's everywhere: in every target, in its
depth and stencil, its draws, its copies and its read-backs. `Backend::mostScale` caps it at the size the device's
images allow (a target 512 of the PSP's pixels across, so 10 on both test GPUs).
- **Targets** are made at the PSP's size and grow to N times it the first time they're drawn into at a scale above
  1 (`fit()`), so a target only ever read back, or never drawn, costs nothing extra.
- **Draws**: the viewport and scissor are multiplied by N; the vertices' positions are already in the PSP's
  sixteenths, and the shader works from the resolution it's given. The 2D sprites' stepping samples each pixel at
  its middle (the GE's texel centres), so `gl_FragCoord` times 16 over the scale lands on the same texels at any N,
  with no half-pixel shift (one was tried; it moved the texels).
- **Uploads** (memory's newer bytes into a target) go through `copy.frag`, drawn N times larger: mode 0 the colours,
  mode 1 the depth, mode 2 the stencil one bit at a time (a stencil can only be written by its test), only the bits
  the target's format keeps and none for 5650; or, where a shader can give the stencil (part 67:
  `VK_EXT_shader_stencil_export`), mode 0 of its EXPORT build, the colours and the stencil in one draw.
- **Read-backs** for the CPU or the GE (a frame buffer it reads, depth, the picture in VRAM) are first blitted to
  the PSP's size with NEAREST into a scratch image (`shrunk`), the stencil copied row by row, and squeezed on the
  CPU, so memory's VRAM always holds the PSP's own pictures and everything that reads it sees what the software
  renderer would.
- **Render to texture**: a copy of a target for a texture keeps the target's scale (`Texture::textureScale`), and
  the shader samples it with its coordinates multiplied by that, so a frame buffer used as a texture keeps its
  detail. A texture running on from one frame buffer into the one below it is taken in two parts, each from its own
  target, before anything is moved (part 117, `holds()`): a move would give the lower one's pages to the texture's
  target, and then the lower one, where it's the frame shown, couldn't be shown from its target (Burnout Legends'
  car select samples its picture as a texture of 1024 rows, held to 512, its rows 272-511 the frame shown).
- **2D triangles' edges** (part 49): above 1x a 2D triangle's texture coordinates are held inside its corners' by
  what half a pixel moves them, half a texel at most (`triangle()`, from the coordinates' slope across the screen;
  the vertex's "held" flag; `draw.frag` clamps them), which is as far as its pixels' middles reach at 1x. The GPU's
  pixels within half a PSP pixel of an edge sampled up to half a texel beyond it before: Ridge
  Racer 2's menu draws its picture as two quads meeting at x = 240, the right one mirroring the left, and the filter
  blended the texel past the picture into a one-pixel line down the middle (`gpuSeams`). At 1x nothing changes.
- **2D sprites' edges** (part 119): above 1x a 2D sprite's pixels are held between the middles of its first and last
  pixels, where the PSP's pixels sample (`sprite()` sets the vertex's "held" flag and puts the sprite's right and
  bottom edges in its u and v, which a stepped sprite doesn't use; `draw.frag` finds its first and last pixels from
  its edges as `spriteJob()` does and holds the GPU's pixel's middle between theirs before stepping). Its other
  pixels step as before; a held one takes the coordinates the PSP's pixel at that edge takes. Before, the GPU's
  pixels in the outer half of a sprite's edge pixels stepped up to half a pixel past them: Burnout Legends' top
  banner (480x64 pixels from a 512x64 texture, CLUT8 in RAM, filtered, repeating) blended its texture's first row,
  dark, into the lower half of its last at 4x (`gpuSpriteSeams`). Not where the texture is a copy of a target at its
  resolution, which has the texels between the PSP's: the GPU's pixels at a texel-for-texel sprite's edges sample
  inside the texel the PSP's pixel takes, so render to texture keeps its detail there; and since part 52 every fetch
  is held inside the picture on the GPU, so such a sprite's edge pixels that step past the rows or columns copied read
  the last of them. At 1x nothing changes.
- **3D draws' texture rows** (part 120): above 1x a 3D PRIM mapped by UV holds the rows of a target's texture that the
  PSP's pixels take (`GE::texelsReached()`: each triangle set up as the GE draws it and its texels found by
  `texelSpan()`, each 3D sprite's by `spriteSpan()`, a filter's second texel only where it weighs something), not the
  texture's height: a 272-row picture sampled as a 512x512 texture was held whole, its target filled from memory past
  the picture over the targets games keep there, and their finish then made it stale (Armored Core's and Sonic
  Rivals' bloom). The GPU's pixels between the PSP's take any rows past those held at the last (part 52). Where the
  PSP's pixels can't be told apart from the corners (clipped, q changing, a reach repeating round) the rows are as
  before. At 1x nothing changes.
- **Textures from targets none drew in since a finish** (part 120): above 1x such a texture comes from the one target
  whose texels it fits and whose filled rows it starts in (`freshTarget()`), not from memory at the PSP's resolution,
  on the grounds the shown picture is taken from such a target (below): memory's changes since are heard and taken
  into it first. Where two fit, neither is taken. At 1x nothing changes.

The shown picture, read back (where it isn't presented): the screen is made `MostShown` (4) times the PSP's size
at most, and the picture is read back at the renderer's scale and copied (nearest) into it. That's the desktop's
path (SDL owns its window), and Android's when the swapchain can't be had. Above 4x the picture is drawn at the
scale but shown at 4x; the read-back's CPU cost grows with the square of the scale (Lumines on the M1: 3 s of the
CPU for 1,500 frames at 1x, 21 s at 4x).

Above 1x the picture is the shown target's even where a finish has put everything in memory since that target last
drew, and so no page is its (part 117, `shownTarget()`): a finish another frame buffer asks for (a PRIM the GPU
refuses, the CPU reaching pixels it drew) leaves memory the target's pixels narrowed, and memory's changes since are
heard (`written()`) and taken into the target before it's shown, as before a draw. Before part 117 such a frame was
memory's 480x272 picture: Burnout Legends' movie-backed menus refuse a full-screen sprite each frame, and every frame
at 4x was native. At 1x memory's picture is the same, and it's still taken.

## Presenting (part 44)

On Android the renderer presents on the window itself, with no read-back: a `Present` command at the end of a
frame's recording (`GPU::show()`) draws the shown target, or memory's picture where the target can't give it (above
1x a target gives it after a finish too: part 117, above), onto an image of a swapchain on the host's
`ANativeWindow`, over the whole of it (the app's view already has the picture's shape). `present.frag` scales it
"sharp bilinear", as the host's whole multiple and the compositor did before: each pixel a block, blended with the
next only over the window pixel between them. It also narrows a 16-bit frame buffer's colours as memory would keep
them. The host's `video()` then neither locks nor draws on the window.
- **The window** is handed over by the host (`PlayStationPortable::window()`, holding a reference with
  `ANativeWindow_acquire`) and given to the GPU on the emulation thread as the next frame is shown (`handWindow()`).
  The surface is made from it (`VK_KHR_android_surface`) lazily, the swapchain when a frame is first presented:
  MAILBOX when the driver has it (no waiting on the compositor), else FIFO; the identity transform, opaque alpha, an
  8888 UNORM format. A resized window or `VK_ERROR_OUT_OF_DATE_KHR`/`VK_SUBOPTIMAL_KHR` rebuilds it next frame.
- **Synchronisation**: each slot has its own `acquired` semaphore, each swapchain image its own `rendered` one, so
  nothing waits on the CPU except the acquire (100 ms at most, then the frame isn't presented).
- **Screenshots**: a presented frame is also blitted (nearest) to the PSP's size into the slot's own buffer and kept
  when the slot is next waited for (`GPU::shot()`), so the host's screenshot still has the picture; since the PSP
  follow-ups of 2026-10-21 (the handoff) a screenshot keeps it at once (`PlayStationPortable::settle()`, below).
- **Falling back**: a surface or swapchain that can't be made gives presenting up (`failed`): the surface is let go
  so the host can lock the window again, and frames are read back as before. `presents()` doesn't depend on the
  window being there, so the host never locks a window the GPU is about to present on. A GPU that stops answering
  (`lost`) gives presenting up too; since the follow-up of 2026-10-21 (the handoff) its window is let go of at the next
  frame as well (`GPU::letGo()`, called by `System::present()`), the surface, with its swapchain, dropped from it where
  the GPU's runs all ended, where before it stayed on the window and the host's draws on it were refused. After a wait
  that timed out (a run that never ended, the GPU perhaps still using them) they were left as they were, the screen
  frozen; since the follow-up of 2026-10-23 they're held, and dropped a frame or more later, once every run has ended,
  its fence signalled or the device lost (`releaseHeld()`). Dropping the surface disconnects it from the window (the
  swapchain alone wouldn't), which puts the window's format and scaling back to their defaults (on the RP6, 16-bit
  buffers, dropped unless the window's size), maybe between the host's request for its frames' size, format and scaling
  and its lock, on another thread; so the host (`PhobosHostAndroid.cpp`'s `lockFrame`) asks again at the lock after the
  first that succeeds on a window it may not have had, and posts a buffer in neither format it writes (`RGBA_8888`,
  `RGBX_8888`) undrawn. After such a loss the window stays the CPU's, so a game loaded again on it can't make its
  surface: it gives presenting up and reads its frames back until the window is made again (derived, not run).
- **The desktop** reads back (SDL owns its window, and its renderer isn't Vulkan's); MoltenVK on the M1 has no
  surface for it.

PPSSPP's presentation (drawing its output framebuffer to the backbuffer with a post-processing pass, and its
render resolution multiplier) informed the design here as before; none of its code is used, copied or translated.

Presenting reports itself: `Backend::presented` is set only when this frame's `vkQueuePresentKHR` succeeded (or was
suboptimal), and `System::present` returns false otherwise (no window, as in the background, or an acquire that
timed out), so that frame is read back and the host draws it. The shrunk copy is kept when its slot is next waited for,
a frame or two later, so a screenshot taken just after a presented frame was the frame before's; since the PSP
follow-ups of 2026-10-21 the host's screenshot has it kept at once (`settle()`: between frames, the host holding the
core, the GE thread drained first where it's on (merged from master on 2026-10-21), then the GPU's runs waited for and
each one's copy kept), so it has the frame presented last.

## Shader blending (part 45)

A draw that blends, uses a logic operation other than copy, or has a write mask keeping part of a channel reads the
target's pixel in `draw.frag` and does from there on what pixel.cpp does, so its result is the software renderer's
to the bit (`settings()`: `reading`, the pipeline's `reads` and `blending`). That's every such draw where the GPU
keeps rasterization order; without it, since part 49, only those the GPU's own blending can't come close to (below):
- **The read**: the target's color is the render pass's input attachment as well as its color attachment, in the
  GENERAL layout, read with `subpassLoad` (`READS`), which every Vulkan GPU has. Each write is narrowed to the frame
  buffer's format (`QUANTIZE` its format), so what's read back is what memory would hold: 5, 6 or 4 bits kept
  between draws as on the PSP, where fixed-function blending kept 8.
- **Blending**: the GE's factors (the colors, alphas, doubled alphas, fixed A and B) and all eight
  operations, the absolute difference included, each term `(2s+1)(2f+1) >> 10` and then added, as pixel.cpp
  multiplies them; then the dither (after blending, as the PSP does it), the clamp, all 16 logic operations, and the
  write mask bit by bit in the format's packing (`packed()`, `unpacked()`). The GPU's own blending and logic
  operations are off for those draws.
- **Order**: a pixel's read has to see the primitive before's write. Where the driver offers rasterization-order
  attachment access (`VK_EXT_rasterization_order_attachment_access`, or ARM's before it) the subpass and pipelines ask
  for it, every pipeline too, and a draw's overlapping primitives stay in one draw (`readsInOrder`). Part 45 also had
  every reading draw wait for the ones before (a `BY_REGION` barrier, a self-dependency of the subpass): with only the
  reading pipelines asking for the order, Turnip on the RP6 had failed the start-up check without it. Since every
  pipeline of the subpass asks, the order covers the draws before a reading one too, and part 49 drops the barrier in
  order: Turnip passes the check and the tests without it, and in a run before and after (from adb's shell, an earlier
  build) GTA's woods ran 59 frames a second with it, 71 without. Without that access a reading primitive has to come
  after a barrier wherever it reads what was drawn before it in the pass: `GPU::emit()` keeps the boxes, in the target's
  pixels, of the primitives drawn into it since the last barrier (at most `MostBoxes`, 64, the last grown to take more),
  and a reading primitive overlapping one of them begins another draw with a barrier before it (`Command::barrier`); one
  overlapping none joins the draw, or begins one without a barrier (part 83: before, every reading draw had one).
  Another target begins another render pass, whose start makes the one before's writes visible. The M1's MoltenVK has no
  such access, nor the Adreno's own driver; there only what the GPU's own blending can't come close to reads ("Without
  rasterization order", below), and on the Adreno's driver nothing. Where the start-up check fails in order, it's run
  again with the GPU blending and the rest split (nothing read where reading apart can't be trusted), then with nothing
  read (`System::startRenderer()`), and the log says how it draws.
- **Clears** of a 16-bit frame buffer are narrowed to its format too, so a reading draw over a cleared pixel reads
  memory's color.
- **Native stays exact**, the software renderer the default; at a scale above 1 the same arithmetic runs on each of
  the GPU's pixels.

The test (`gpuBlending`, "gpu blending in the shader against the software renderer"): random sprites over a random
background of random colors and stencils, blended with random factors, operations and fixed colors, dithered or
not, with random logic operations and write masks keeping part of a channel, then a clear through such a mask, in
each of the four formats at 1x and 2x: read back byte for byte the software renderer's, with reading draws counted
and, without rasterization order, draws split. pspsdk's blend
sample went from 68.7% of pixels the same to 100%.

On the RP6 (Adreno 740, Turnip from the Driver Manager, in order; logcat's "PSP" start-up line says which way:
"blending in the shader, in order" or "overlaps apart"): Lumines' menus 60 frames a second at Native (5.2 ms a
frame); Burnout Legends' menu, its 3D attract scene behind, 60 at Native (14.4 ms) and 51.4 at 4x (18.3 ms, a
heavier attract scene, the GPU 20% busy); the pictures right to the eye (a speed check: part 117 found Burnout's
menus shown at 4x as memory's 480x272 picture, on the desktop and in the owner's screenshot from the RP6). The GPU
tests, built for Android and run on the Adreno's own driver (no rasterization-order access: `cmd gpu vkjson`), pass
with the draws split. (Part 49: in games that driver's reads go wrong, and nothing reads there now.)

### Without rasterization order (part 49)

A 3D game blends thousands of primitives a frame, and split apart each became a draw and a barrier: Midnight Club
3's race made 4 million draws in 300 frames, 1.3 frames a second on the M1 and 13 on the RP6's own driver, against
38.2 and 32.2 with the GPU blending. So without the order (`Backend::readsBlending` off), blending in an 8888 frame
buffer by the factors and operations the GPU has is the GPU's again, and only what it can't come close to reads,
split as above (`settings()`: `unlike`): a write mask keeping part of a channel, a logic operation, the absolute
difference, doubled alphas, and any blend in a 16-bit frame buffer. There the PSP narrows each blend's result to the
format, dithered, before the next blend reads it, and the GPU's 8-bit target drifted by whole steps over layered
blends: Peace Walker's title (5551, dithered, additive noise over alpha blends) was 39.7% identical on the M1 that
way, 99.7% reading. Those are few in the scenes measured (Midnight Club 3 and GTA blend in 8888, Lumines a few 5551
sprites a frame), and in order every blend still reads.

**The GPU's blending, closer** (`draw.frag`'s `TERM`): where it takes output 0 as it is (its source factor one),
the shader makes that the PSP's whole-number source term, `(2s+1)(2f+1) >> 10`, and puts it a quarter of a step below
itself where the GPU adds the destination's term, above where it subtracts. The PSP drops each term's fraction and
then adds; the GPU adds and rounds once, and the quarter puts its rounding where the PSP's dropped fractions land
nearly always. In a model of alpha blending over every value that took channels the same from 50.6% to 93.7% (92.7%
blending in half floats); `gpuBlendingApart`'s random 8888 blends are 8893 channels of 9216 the same on the M1 and on
both of the RP6's drivers, none more than 8 apart; pspsdk's blend sample is 100% the same through the GPU's blending.
The 16-bit narrowing still isn't done there. The dither is (part 83): the PSP adds it to the blended color, so the
shader adds it to the term (subtracts it where the GPU subtracts the term from the destination's: `TERM` 3), and the
GPU's sum carries it. Death Jr. II blends its bloom over the scene with a dither matrix of ones and twos, and feeds
the result back into the next frame's bloom: without the dither it settled 13% darker, the glow gone.

**Qualcomm's own driver** (the RP6's, build of 12/27/23) passed the start-up check's small pictures, but in a game's
frame buffer a draw that read sometimes saw the pixels as they were before the draws just before it, barrier or not
(a memory or image barrier, shader-read access as well): Midnight Club 3's menu was 10% identical reading. So on that
driver, without the order, nothing reads (`vulkan.cpp`, by `VkPhysicalDeviceDriverProperties`' driver ID), and its
16-bit blends are the GPU's too. The start-up check gained a game-sized picture (480x272 in rows of 512: 128 opaque
sprites, each under a blended one moved a few pixels, through a write mask keeping part of each channel), which
caught that driver some of the time. A driver that fails the check in order is checked again without the order, the
GPU blending (with nothing read where reading apart can't be trusted: `Backend::readsApart`), and if reading fails
then too, checked again with nothing read (`System::startRenderer()`). The
log's start-up line says "blending in the shader, in order", "blending in 8888 by the GPU, the rest in the shader,
overlaps apart", or "blending by the GPU".

PPSSPP's shader blending (its framebuffer fetch and its copies of the destination) was a guide to the approach only;
none of its code is used, copied or translated.

## Vulkan (fast) (part 53)

The owner's choice (2026-10-09): three PSP renderers, Software (exact, the default), Vulkan (accurate: everything
above) and Vulkan (fast), whose job is speed, "very close" as PPSSPP's hardware renderer is. PPSSPP's hardware
transform (vertex decoding on the CPU, the transform, skinning and lighting in a generated vertex shader) informed
the design; none of its code is used, copied or translated.

**What it does differently** (`GPU::fast`, `GPU::vulkan(..., fast)`, the core's "Renderer" option "Vulkan (fast)"):
- **The GPU transforms and lights 3D** (`GE::Renderer::meshes()` and `mesh()`, `gpu.cpp`, `shaders/transform.vert`).
  A 3D PRIM of triangles (a list, strips, a fan, a curved surface's strips) is handed over as the vertex type laid
  its vertices out, morph targets blended by the GE as it reads them (`GPU::Model`: position, normal, texture
  coordinates, color, eight weights, and its PRIM's settings' index), untransformed. `transform.vert` does what
  `transform.cpp` and `lighting.cpp` do: skinning (up to eight bone matrices), the world, view and projection
  matrices, the GE's lighting in its own whole numbers (the 2c + 1 factors, products shifted down 10 bits into a
  level, then times the cosine's share and the fading's, each a level of its own, 256 times the amount rounded down,
  as round 6 measured it: docs/psp-core.md, part 75; the quick power from a float's bits, four lights of every kind,
  the shine kept apart or added),
  texture coordinates (scaled, by the texture matrix from any source, or environment-mapped from two lights) and
  fog; then the screen position cut to the GE's sixteenths of a pixel toward 2048, as `project()` cuts it, and the
  depth held to 0-65535 at each corner, as `project()` holds it (the GE steps the held depths between the corners;
  a depth clamped at each pixel instead differed inside a triangle crossing the far plane). The position's
  arithmetic is `precise` (done as written, nothing fused or reordered by the driver's compiler), and `gl_Position`
  is invariant, so the same vertex lands on the same place and depth whatever else the pipeline does (GTA's cars
  draw their gloss over their body with a depth test of equal: without it the gloss was missing).
- **The GE keeps its rules for which triangles are drawn** (`GE::meshTriangles()`). It works out where each corner
  lands (its position alone, `clipPosition()` and `project()`: the same operations as `transform()`, so the same
  numbers but for a float's rounding: the world, view and projection matrices made one, once a PRIM) and drops the
  triangles it wouldn't draw: out of sight (a corner off its 4096-pixel screen, depths outside the range as
  DEPTH_CLIP_ENABLE has it), behind the camera, no area, facing away. A triangle reaching past the near plane, or with
  a corner behind the camera (which the GE projects through its w, as the GPU doesn't), it transforms, cuts and draws
  itself, as in the accurate mode, where it comes among the others, so the order is kept: the GPU's clipper would
  blend a cut corner's colors and fog straight across the screen, not in clip space as the GE does (a ground mesh
  running under the camera, its colors random: 67.6% of pixels the same as the software renderer the GPU's way,
  95.6% the GE's, as the accurate mode). The rest go to the GPU whole, in runs between those, each triangle's last
  corner first (the GPU takes a flat triangle's colors from its first corner, the GE from its last); the GPU culls
  and clips nothing more.
- **One draw for many PRIMs**: each PRIM's settings (`GPU::Transformed`: its matrices, viewport, lights, material,
  fog, texture mapping and bones, 1,168 bytes) are a block of the run's storage buffer, the same block again where a
  PRIM's settings are the last one's, and each vertex names its block; PRIMs drawn alike are one indexed draw,
  whatever their matrices. (A uniform block per PRIM, its first form, split the draws in two and left Turnip's GPU
  more work at each finish: GTA's city ran slower than the accurate mode.)
- **Skinning, lighting and mapping are the block's to say**, not the pipeline's: as constants they multiplied the
  pipelines (Peace Walker made dozens more, 5 ms a frame of compiling over a 300-frame run on Turnip). The pipeline
  key has only what the GPU's fixed stages need, and FLAT.
- **Left to the GE**, as in the accurate mode: a PRIM of fewer than 16 vertices (`GPU::MeshLeast`: each PRIM costs
  its settings' block, and a skinned one's bones differ from PRIM to PRIM; Peace Walker draws 5,000 PRIMs a frame of
  three triangles each, which the GPU's way made slower); clear mode (each triangle's stencil from its own last
  corner); and a PRIM whose pipeline the driver won't make (`Backend::drawable()`, asked before anything's recorded).
- **The GE's own 3D triangles among the meshes** (`GPU::screenTriangle()`, docs/psp-core.md, part 92): those of a
  PRIM left to the GE, and a mesh's cut at the near plane, are recorded as models placed already (`Model::OnScreen`:
  the GE's place, depth, clip w, q, fog, coordinates, colors and flags), with the PRIM's state as its meshes take it,
  and `transform.vert` hands them on with `draw.vert`'s arithmetic on the same numbers: the same pixels as a draw of
  their own, and the meshes before and after them, the small PRIMs between, one draw. (Army of Two drew 3,144 draws a
  frame alternating between the two, 642 now; Ghost of Sparta's menu 3,684, now 346.) Recorded without a call
  (part 100): on the RP6's Cortex-X3 they still cost Super Monkey Ball, Chains of Olympus and Army of Two a little
  against drawing them apart, in the driver's and the GPU's work for the larger draws, and gain Ghost of Sparta and
  Killzone more. `draw.vert` doesn't declare its position invariant as `transform.vert` does, so a driver could
  compile the same expression apart in the two: fast mode's corners alone, by a float's rounding.
- **The filter chosen once a triangle**, as the GE chooses it: `draw.frag` takes the texels a pixel covers from the
  texture coordinates straight across the screen (`vertexTexels`, `noperspective`), whose steps are the triangle's
  own texels to its pixels: the GE's ratio exactly, for a triangle the GE didn't cut. Above 1x the linear filter so
  chosen is the GPU's own for a decoded texture whose picture is the GE's whole texture (one filtered fetch a pixel;
  part 134), a step from the GE's sixteenths; at 1x, in the accurate mode, for a copy of a frame buffer and for a
  picture a decode holds short it is the GE's exactly.
- **The rasterizer's depth** (part 124): a fast-mode pipeline whose key's `depths()` says the depth decides the test
  or is written takes no `gl_FragDepth` (`draw.frag`'s DEPTHS build, which the accurate mode keeps), so the GPU may
  test the depth before the fragment shader runs and reject overdraw's layers early. The depth tested and written is the rasterizer's
  interpolated depth, not the GE's floored 16-bit one: its last 1/65536 is given up and z-fighting within it can
  settle another way (2.8% of Ghost of Sparta's title pixels at 5x differ from the GE-floored-depth picture, master's
  fast mode, 0.13% by more than 8 levels). A depth read back is the rasterizer's too (`Backend::depthBuild()` reports 0 for fast mode's pipelines).
- **The GPU's own blending throughout**: nothing read in the shader, no rasterization order asked for (as on
  Qualcomm's driver without it, part 49: 8888 blends with the PSP's source term, 16-bit frame buffers keeping 8 bits
  between blends, blended pixels not dithered).
- **Anything else as Vulkan (accurate)**: 2D (through mode), 3D sprites, lines and points, the texture path (above
  1x, a decoded picture that is the GE's whole texture excepted: the GPU's own, part 134), render to texture, the
  frame buffers on the GPU, presenting and upscaling.
- **The start-up check** draws 3D triangles in perspective (smooth, half lit, some textured, four PRIMs of six)
  through the GPU's transform against the software renderer: at most one pixel in 50 more than 8 levels apart. Where
  that part alone fails (or the triangles never reached the GPU's transform), the check runs again with the GE
  transforming, saying so, and fast mode goes on with the GPU's blending alone. It draws the GE's own 3D among the
  meshes as well (PRIMs of six corners, lit, textured, the shine kept apart; a mesh's triangle cut at the near plane):
  where only that fails, the check runs again with those drawn apart (`GPU::screenMeshes` off, `screenMeshesFailed`),
  the GPU still transforming the rest. Where anything else fails, the
  software renderer draws the game, as in the accurate mode. (MoltenVK refused the first `transform.vert`, a helper
  named `signbit()` clashing with Metal's own, and the 3D drew nothing: `drawable()` and the check each catch that
  now.)

**What the GE does that fast mode doesn't** ("very close"): step colors, fog and depth in its 16384ths (the GPU
interpolates); and the accurate mode's shader blending. And one case the two paths split: a second pass with a depth
test of equal over a model drawn first as one large PRIM and then as small ones (or the other way) meets depths a
float's last bit apart, the GPU's transform against the GE's (a scene made to show it: 181 of its 3,448 pixels
missed); passes over the same PRIMs, as games draw them, meet exactly.

Also in part 53, for both Vulkan modes: eight slots instead of three (fast mode hands the GPU more runs a frame, and
with three slots its emulation thread kept waiting a moment for the run three back, which had the scheduler move it
to slower cores), with at most two frames in flight (a run that shows a frame first waits for the run that showed the
one before the last, by its serial, so that where the GPU is the bound the frames shown, and the player's input,
aren't late). Handing
the recording over every 512 commands instead of 128 was tried too and kept at 128: Midnight Club 3's menu, which
finishes every frame, ran slower. And the descriptor sets bound again from set 0 up at every render pass (a copy's
pipeline layout bound between left them undefined; drivers kept them anyway).

## OpenGL (after Vulkan)

The renderer (`gpu.cpp`: targets, ownership, render to texture, the texture cache, the settings' mapping, the
vertices) knows nothing of Vulkan: it records commands (`GPU::Recorded`: draws with their states, uploads, read-backs,
copies) for a backend (`GPU::Backend`) to run. The OpenGL backend (OpenGL ES 3.2 on Android, 3.3 or 4.x on desktops)
runs the same commands: targets as framebuffer objects with depth-stencil renderbuffers, the same GLSL compiled by the
driver (the specialization constants become `#define`s, one program per key), dual-source blending through
`GL_EXT_blend_func_extended`, and pixel buffer objects for asynchronous read-backs. The same tests and harness measure
it against the software renderer.

## Accuracy: how it's measured, and what differs

The software renderer is the reference. Two tools compare against it:
- **`tests/psp/gpu.cpp`** (in `tests/psp/run-tests.sh`, skipped where there's no Vulkan GPU): random 2D sprites, flat
  and textured (1:1, enlarged, shrunk, mirrored, in clear mode too), in each of the four frame buffer formats, must
  come out **byte for byte the same** as the software renderer's; a frame buffer drawn and then sampled as a texture
  (the copy taken on the GPU) the same again; pspsdk's samples run by two machines alike but for the renderer, every
  frame's picture compared, with the share of pixels the same and how far apart the rest are printed, and no more than
  3 channels in 1000 more than 8 levels off; a GPU that stops answering, with a pretend backend; PRIMs the renderer
  refuses (a frame buffer whose drawing runs past VRAM's end, and a pretend backend that makes no targets) drawn by
  the software renderer, the same; render to texture from 300 places and sizes, its copies kept to the bound; and the
  depth buffer following memory's changes (cleared by the CPU between two depth-tested sprites, and a color pixel
  written between them not bringing memory's older depth back). Each machine takes the renderer with
  `GE::setRenderer()`, which has it forget the machine before's VRAM.
- **A harness for the owner's games** (scratch, never committed; its numbers here): from a scene's state, the same
  frames drawn by the software renderer and then by the GPU renderer, each run unbroken, every frame's picture
  compared: the share of pixels identical, and each differing channel counted as 1-2, 3-8 or more levels apart.

pspsdk's samples (M1): clut, blit, doublelist and gu 100% the same; celshading 100% (176 channels a level apart);
cube 99.7%, envmap 99.4%; blend 68.7% (its blended pixels all a level or two apart), 100% since part 45.

The owner's games, 10 frames each from the verified scenes. Before part 45, on the RP6 (part 41's code):

| Scene (game) | Pixels identical | Channels apart by 1-2 | 3-8 | more |
|---|---|---|---|---|
| Lumines, demo | 52.6% | 1,159,746 | 99,215 | 209 |
| Peace Walker, title | 41.4% | 0 | 738,861 | 842,011 |
| Midnight Club 3, profile menu | 65.0% | 863,984 | 60,947 | 3,387 |
| Midnight Club 3, night race | 28.4% | 1,855,697 | 300,805 | 3,549 |
| Liberty City Stories, park edge | 46.0% | 1,188,948 | 34,244 | 6,428 |
| Liberty City Stories, woods | 43.0% | 1,348,394 | 20,498 | 1,986 |

(Part 36 said the M1's were the same; they aren't quite without shader blending: 52.7%, 41.3%, 60.0%, 27.6%, 43.9%
and 42.6%, in that order.)

After part 45, the same scenes on the M1 (MoltenVK; blending in the shader, overlaps apart), states migrated from
layout 15 to 17. Peace Walker's title wouldn't load (its program hash no longer matches the disc's EBOOT):

| Scene (game) | Pixels identical | Channels apart by 1-2 | 3-8 | more |
|---|---|---|---|---|
| Lumines, demo | 97.8% | 62,942 | 13,338 | 272 |
| Midnight Club 3, profile menu | 97.6% | 41,814 | 10,031 | 3,333 |
| Midnight Club 3, night race | 89.2% | 202,401 | 7,456 | 774 |
| Liberty City Stories, park edge | 77.4% | 397,544 | 3,145 | 1,588 |
| Liberty City Stories, woods | 82.2% | 333,806 | 5,163 | 2,207 |

After part 49: the six scenes remade at StateVersion 17 (kept outside the repository; the race and the
city with the accelerator held, the city in place of the park's edge; Peace Walker's title loads again), 10 frames
each. On the RP6 from adb's shell, the runner gets the system's driver (Qualcomm's), not the app's: the app hands the
core the Driver Manager's driver through libadrenotools. Qualcomm's driver has no rasterization order and reads
nothing (above), so the GPU blends everything:

| Scene (game) | Pixels identical | Channels apart by 1-2 | 3-8 | more |
|---|---|---|---|---|
| Lumines, demo | 73.0% | 646,394 | 128,032 | 502 |
| Peace Walker, title | 40.4% | 0 | 740,466 | 824,039 |
| Midnight Club 3, profile menu | 88.7% | 236,941 | 11,273 | 3,324 |
| Midnight Club 3, night race | 67.1% | 681,781 | 31,554 | 5,806 |
| Liberty City Stories, city | 52.2% | 909,324 | 4,537 | 1,666 |
| Liberty City Stories, woods | 49.3% | 1,054,982 | 8,662 | 2,199 |

The same driver before part 49, reading in the shader with its draws split: 59.3%, 100.0%, 10.0%, 34.5%, 47.3% and
32.2% (its reads wrong in all but Peace Walker's title: noise, up to 3.3 million channels more than 8 apart); with
the GPU's blending as it was (no `TERM`): 45.6%, 39.8%, 78.7%, 33.9%, 41.4% and 39.2%. Peace Walker's title, all
5551 with dithering, is the one left whole steps apart (8, 16, 25 levels: its layered noise a little brighter); the
rest are mostly a level apart.

On the RP6 with Turnip, the app's driver (the runner opening Turnip's `.so` itself as the app does, a scratch
patch), in order, every blend read:

| Scene (game) | Pixels identical | Channels apart by 1-2 | 3-8 | more |
|---|---|---|---|---|
| Lumines, demo | 97.8% | 63,552 | 13,774 | 242 |
| Peace Walker, title | 100.0% | 0 | 326 | 115 |
| Midnight Club 3, profile menu | 97.5% | 42,768 | 10,364 | 3,315 |
| Midnight Club 3, night race | 87.8% | 248,585 | 8,060 | 1,093 |
| Liberty City Stories, city | 73.4% | 509,055 | 4,191 | 1,673 |
| Liberty City Stories, woods | 80.6% | 378,827 | 5,624 | 2,197 |

On the M1 (MoltenVK, no rasterization order: blending in 8888 by the GPU, the rest read; before part 49 every blend
read, and the 3D scenes ran at 1-3 frames a second):

| Scene (game) | Pixels identical | Channels apart by 1-2 | 3-8 | more |
|---|---|---|---|---|
| Lumines, demo | 77.9% | 550,666 | 14,190 | 348 |
| Peace Walker, title | 99.7% | 0 | 3,638 | 1,258 |
| Midnight Club 3, profile menu | 92.6% | 138,645 | 9,986 | 3,324 |
| Midnight Club 3, night race | 80.3% | 375,181 | 8,460 | 1,093 |
| Liberty City Stories, city | 52.9% | 968,787 | 3,849 | 1,683 |
| Liberty City Stories, woods | 61.9% | 799,829 | 6,095 | 2,207 |

What differs after shader blending:
- **Texel edges and rasterization** are most of what's left: where the GPU's interpolated texture coordinates land
  on the other side of a texel's edge from the GE's per-pixel division, and edges where the GPU's fill rule and the
  GE's disagree by a pixel. Those show as channels a level or two apart (and a few farther) over the 3D games'
  textured surfaces.
- **Blending's rounding**, the dithering of blended pixels, and the 8 bits kept between draws of a 16-bit frame
  buffer are gone where the GPU reads the frame buffer (part 45); pspsdk's blend sample is 100% the same. Where the
  GPU blends (in 8888 without rasterization order; everything on Qualcomm's own driver), its rounding is mostly the
  PSP's (`TERM`, the dither in it since part 83) and the rest a level apart, and on Qualcomm's driver a 16-bit frame
  buffer keeps 8 bits between blends.
- **Known approximations** still: the depth buffer not read back but for a texture through VRAM's depth views (so
  the CPU, a block transfer, a palette load, a texture through the plain copies or a PRIM the software renderer draws
  sees memory's depth, not the GPU's: part 90); depth not taken between depth buffers of other row widths over the
  same memory, and an older, wider frame buffer's columns past the newest's not put into memory; a change to the
  depth buffer's bytes refills all of each 16 KiB it touches; a PRIM's pixels past its frame buffer's row end cut at
  the row; textures past a frame buffer's row; in fast mode, a texture's rows past its frame buffer's held at its
  last where the PRIM's rows aren't known (part 83); a 4444 frame buffer's increment and decrement stepping its
  stencil by one (part 90); the GPU's corners' depths not whole numbers as the GE's are (draw.cpp's `stepped()`),
  so its depths come out one more than the GE's at about half the pixels of a 3D surface (part 93); within one PRIM,
  a primitive blending by the frame buffer's alpha over pixels an earlier primitive of the same PRIM changed the
  stencil of without the colors' alpha (the alpha is set from the stencil before a PRIM, not between its
  primitives: part 93); and, for a backend that can't read the frame buffer, the older blending and logic
  approximations.

The pictures look the same to the eye in the scenes measured; nothing is missing or misplaced.

**Vulkan (fast)** (part 53), the same seven scenes on the RP6, 10 frames each against the software renderer, beside
the accurate mode on Turnip from the same build (Qualcomm's own driver gives fast mode the same pictures, to a few
dozen channels):

| Scene (game) | Accurate (Turnip): identical | Fast: identical | Fast: channels apart by 1-2 | 3-8 | more |
|---|---|---|---|---|---|
| Lumines, demo | 96.6% | 72.9% | 651,256 | 128,428 | 500 |
| Peace Walker, title | 100.0% | 40.4% | 0 | 740,466 | 824,039 |
| Midnight Club 3, profile menu | 97.0% | 88.0% | 245,103 | 12,632 | 3,648 |
| Midnight Club 3, night race | 95.0% | 71.5% | 528,450 | 29,984 | 5,975 |
| Liberty City Stories, city | 95.4% | 57.8% | 782,726 | 4,243 | 2,026 |
| Liberty City Stories, woods | 91.5% | 52.4% | 947,943 | 8,316 | 2,034 |
| Peace Walker, tutorial play | 99.2% | 55.0% | 0 | 516,704 | 899,566 |

Fast mode's differences are mostly a level or two in the 3D scenes: colors and fog interpolated by the GPU instead
of stepped in the GE's 16384ths, over every lit and fogged triangle. Peace Walker's are its 16-bit frame buffer
blended by the GPU (8 bits kept between blends, blended pixels not dithered): a 5-bit channel's step is 8 levels, so
they count as 3-8 or more, but spread evenly over the picture as a different dither, not as anything misplaced.
Lumines' are its 5551 sprites' blending, likewise. Nothing is missing, misplaced or wrongly colored to the eye in
these scenes (the pictures side by side, and the differences' maps); the near plane's cut triangles, whose colors
and fog the GPU's clipper got wrong before the review (a test scene's ground mesh running under the camera, its
colors random: 67.6% the same, now 95.6%, as the accurate mode), come from the GE as in the accurate mode.

## Speed

**Part 52** (the Vulkan renderer's own waste, both modes): profiled on the RP6 (simpleperf, call graphs, Turnip),
Midnight Club 3's race spent 26.4 ms a frame on the emulation thread with Vulkan against 17.8 with seven software
threads: `own()` telling memory of every PRIM's rectangle (2.7 ms), the bloom's finish every frame (a 2.7 ms wait,
the read-back's narrowing, the targets filled again, a 1 MB texture decoded and uploaded), 25 textures decoded again
every frame and their images made and destroyed (about 2.6 ms), and pipelines made in the run's first frames (2.5 ms
a frame over 300). The fixes are above ("Submitting", "Render to texture", "The texture cache"); pictures are byte
for byte the same (the six scenes, 10 frames each, before and after, on the M1; the software renderer's every frame
and state, at 1 and 7 threads). The runner from adb's shell reads the shown frame back each frame and waits for the
GPU; the app presents and doesn't, and its emulation thread is pinned to the prime core, which adb's shell can't
do: there the waits let the scheduler move the thread to slower cores at lower clocks. So the runner's
`--late-frames` (System's "Late Frames") takes each frame's picture as a shot on the GPU, a few frames late, and
nothing waits a frame: the app's way. Medians of three runs, 300 frames, frames a second (the emulation thread's ms a
frame), Turnip and Qualcomm's own driver:

| Scene | Software 1 / 7 threads | Turnip before | Turnip, read back / late | Qualcomm before | Qualcomm, late |
|---|---|---|---|---|---|
| Midnight Club 3, race | 23.6 / 53.2 (18.7) | 34.5 (26.4) | 47.0 / **52.6 (18.8)** | 33.1 (28.6) | **46.9 (21.1)** |
| Midnight Club 3, menu | 29.9 / 69.2 (13.7) | 49.7 (18.1) | 68.1 / **68.0 (12.8)** | 46.3 (20.0) | **64.0 (14.4)** |
| Liberty City Stories, city | 38.3 / 71.8 (12.4) | 63.3 (14.4) | 50.1 / **76.3 (11.6)** | 59.9 (15.9) | **75.7 (12.7)** |
| Liberty City Stories, woods | 38.8 / 70.9 (12.1) | 75.1 (11.7) | 53.1 / **79.0 (10.4)** | 73.9 (12.7) | **94.7 (10.0)** |
| Peace Walker, title | 66.4 / 224.4 (4.1) | 343.0 (1.9) | 132.4 / **780.7 (1.2)** | 360.0 (2.1) | **670.0 (1.4)** |
| Lumines, demo | 92.0 / 180.3 (4.7) | 205.7 (3.4) | 199.4 / **508.7 (1.7)** | 198.1 (3.9) | **390.4 (2.2)** |
| Peace Walker, tutorial play | 79.6 / 98.1 (9.1) | 73.9 (12.2) | 105.8 / **105.8 (8.4)** | 68.0 (13.6) | **93.3 (9.9)** |
| WipEout Pure, race | 16.5 / 16.2 (51.3) | 18.9 (43.3) | 36.2 / **36.2 (22.0)** | 21.0 (39.3) | **60.9 (14.5)** |

Read back each frame (the desktop's way, and the runner's before), Turnip's LCS scenes and Peace Walker's title come
out slower than before (the CPU idles at each frame's wait and the scheduler moves it); presented, as the app runs,
every scene is faster, and Vulkan is level with seven software threads or ahead (WipEout over twice as fast).
WipEout renders off screen and copies its picture by block transfers, which go through memory: two finishes a frame.

**Part 53** (Vulkan (fast), and eight slots for both modes): the same runner, late frames, 450 frames from each
scene's state, medians of three; frames a second over the whole run, then over its last 300 frames (after a
150-frame warm-up, the pipelines made by then: a session's first minutes make them, a few dozen); the software
renderer's from the same day:

| Scene | Software 1 / 7 threads | Turnip: accurate / **fast** | Qualcomm's: accurate / **fast** |
|---|---|---|---|
| Midnight Club 3, race | 22.8 / 52.5, 53.8 | 54.5, 62.3 / **49.2, 67.1** | 49.1, 59.1 / **47.9, 63.2** |
| Midnight Club 3, menu | 29.2 / 67.3, 67.0 | 69.5, 75.1 / **65.2, 77.4** | 65.5, 73.4 / **60.0, 70.9** |
| Liberty City Stories, city | 37.4 / 70.4, 70.1 | 85.7, 92.3 / **85.9, 105.1** | 78.0, 87.4 / **78.8, 96.5** |
| Liberty City Stories, woods | 37.9 / 71.0, 71.3 | 88.3, 93.8 / **102.3, 126.5** | 98.2, 110.8 / **83.5, 99.5** |
| Peace Walker, tutorial play | 79.2 / 100.6, 103.1 | 108.3, 121.5 / **105.2, 125.0** | 97.4, 114.8 / **93.1, 113.7** |
| WipEout Pure, race | 17.0 / 16.8, 17.1 | 37.4, 39.6 / **55.4, 79.7** | 63.7, 75.5 / **55.2, 76.5** |
| Peace Walker, title | 66.8 / 220.4 | 867, 1253 / **957, 1277** | 602, 798 / **599, 797** |
| Lumines, demo | 91.8 / 176.1 | 527, 722 / **535, 709** | 419, 609 / **416, 606** |

Once its pipelines are made, fast mode on Turnip (the app's driver) is ahead of the accurate mode in every 3D scene
(3% in Peace Walker's play and MC3's menu, 14% in the city, 35% in the woods, twice in WipEout) and ahead of seven
software threads by 16-77% (WipEout 4.7 times); the emulation thread's ms a frame after the warm-up, accurate
against fast: race 15.9 / 14.8, city 10.6 / 9.3, woods 8.7 / 7.2, WipEout 19.8 / 10.3. Over the whole run, the first
150 frames' pipelines (more of them in fast mode) eat most of that: the race 49.2 against seven threads' 52.5, until
part 54 keeps the pipelines between sessions (below). On Qualcomm's own driver fast mode is within 10% of the
accurate mode either way (the city 10% ahead, the woods 10% behind) and 6-40% ahead of seven threads: its CPU time
is lower (the woods 8.4 ms a frame against 8.6) but its GPU is slower with the vertex shader's work, the lighting
with it, so the emulation thread waits for runs to finish (the woods 1.7 ms a frame against 0.6; Midnight Club 3's
menu, which finishes every frame, 2.8 against 2.2, and 3.8 before the GE culled for the GPU, which drew 3.5 times
the triangles). The two frames in flight cost the 2D scenes' uncapped speed on Qualcomm's driver (Peace Walker's title
1188 → 798), nothing at the app's 60. What fast mode cost on the way: the GE deciding which triangles are drawn (the
review's fix for the near plane) costs the race about 1.3 ms a frame of the CPU's (74.0 → 67.1 frames a second
after the warm-up), the city 115.8 → 105.1; the world, view and projection matrices made one for it won back 3% of
that.

**Part 54** (the pipelines kept between sessions): each scene run twice from its state with the runner's
`--pipeline-cache`, the first from an empty cache, the second from what the first kept; the time the driver took
making the pipelines, and frames a second over the whole 450 frames:

| Scene | Turnip fast: pipelines, ms, fps (first / second) | Qualcomm's fast | Turnip accurate | Qualcomm's accurate |
|---|---|---|---|---|
| Midnight Club 3, race | 79: 2589 / 1.2 ms, **49.2 / 67.1** | 2587 / 23 ms, **47.8 / 63.9** | 872 / 0.8 ms, 54.3 / 60.2 | 1497 / 14 ms, 49.2 / 57.6 |
| Liberty City Stories, city | 47: 1074 / 0.6 ms, **85.5 / 103.6** | 1258 / 13 ms, **78.8 / 95.7** | 403 / 0.5 ms, 85.6 / 90.9 | 734 / 8 ms, 78.5 / 87.5 |
| Peace Walker, tutorial play | 44: 790 / 0.6 ms, **105.2 / 123.8** | 1106 / 12 ms, **93.1 / 113.0** | 462 / 0.5 ms, 108.5 / 119.7 | 821 / 8 ms, 97.4 / 113.8 |
| WipEout Pure, race | 78: 2559 / 1.2 ms, **55.4 / 78.6** | 2423 / 24 ms, **55.1 / 75.6** | 757 / 0.9 ms, 37.3 / 39.5 | 1227 / 12 ms, 63.9 / 75.6 |

So from a game's second session on, fast mode is ahead of seven software threads over a whole run from a state too
(the race 67.1 against 52.5, the city 103.6 against 70.4, Peace Walker 123.8 against 100.6), as fast as after its
warm-up. Fast mode makes more pipelines than the accurate mode (its transform pipelines, 79 against 62 in the race)
and each takes Turnip longer (33 ms against 14), which the first session still pays. The files: 0.5-1.3 MB (Turnip),
0.15-0.5 MB (Qualcomm's driver) for a scene's pipelines.

**Part 63** (both modes: render-to-texture copies of what changed, a texture from two frame buffers, texels kept): the
same runner, late frames and the pipelines kept, the emulation thread pinned to the X3 as Phobos pins it, 300 frames
from each scene's state, means of two rounds with each runner first in one, frames a second, base -> this; at 4x the
runner's late frames taken at the PSP's size and its screen the PSP's (a scratch patch, as the app's presenting reads
nothing back):

| Scene | Turnip accurate | Turnip fast | Qualcomm's accurate | Qualcomm's fast |
|---|---|---|---|---|
| Killzone, menu | 30.2 -> **48.6** | 38.6 -> **73.1** | 29.6 -> **42.7** | 29.5 -> **42.6** |
| Midnight Club 3, menu | 78.6 -> **110.7** | 80.9 -> **115.0** | 76.0 -> **105.0** | 75.2 -> **108.7** |
| Killzone, menu, 4x | 4.4 -> **12.9** | 4.9 -> **17.0** | 4.5 -> **14.0** | 4.5 -> **14.0** |
| Midnight Club 3, menu, 4x | 40.6 -> **57.1** | 50.1 -> **78.9** | 42.4 -> **71.2** | 39.0 -> **63.6** |

The other scenes (MC3's race, LCS's city and woods, WipEout, Lumines) are level, at 1x and 4x, within their rounds'
spread; a finish putting back only the pages each target drew in (a page at a time) made WipEout 3% faster at 1x.
Killzone's menu is still the GPU's bound at 4x (1,100 render passes a frame, each a copy and a draw); MC3's menu now
shows its frames from the GPU instead of finishing every frame. Tried and dropped there (docs/psp-core.md, part 63):
render passes over only what their draws reach, fewer barriers around copies and uploads, passes leaving the depth and
stencil unloaded, and textures made again from ones let go of (WipEout 6% slower on Turnip).

Host frames a second, the same 300 frames from each scene's state (the M1's GPU runs 120): the software renderer on
1 and 7 drawing threads, then the Vulkan renderer (one thread: the GE's).

| Scene (game) | RP6 (Adreno 740): 1, 7 threads, Vulkan | M1 (MoltenVK): 1, 7 threads, Vulkan |
|---|---|---|
| Lumines, demo | 87.7, 127.8, **295.2** | 117, 347, **408** |
| Peace Walker, title | 65.7, 224.0, **393.4** | 108, 427, **531** |
| Midnight Club 3, profile menu | 23.6, 26.5, **52.7** | 27, 53, **58** |
| Midnight Club 3, night race | 21.2, 24.2, **37.5** | 28, 46, **36-41** |
| Liberty City Stories, park edge | 37.0, 49.3, **69.4** | 45, 82, **74** |
| Liberty City Stories, woods | 38.5, 54.5, **94.4** | 34, 105, **107** |

On the RP6 the Vulkan renderer is 1.5-2.3 times the seven-thread software renderer, and frees the six drawing
threads' cores. On the M1, whose CPU draws fast, it's level with seven threads in the 3D games: there what's left is
the CPU's emulation (the GE's thread does the transform and setup in both renderers). The GPU itself is far from busy:
on the RP6 the CPU waits 0.3-1.5 ms a frame for it, and spends 0.25-2.8 ms recording and submitting.

Part 49, the scenes remade at StateVersion 17 (the race and the city with the accelerator held), the runner from
adb's shell with the Phobos app not running, means of two steady rounds (a first, slower round after the device had
run 10x in the app was dropped); the RP6's Vulkan on the system's driver (Qualcomm's) and on Turnip (the app's,
opened by a scratch patch); the M1 one round:

| Scene (game) | RP6: 1, 7 threads, Vulkan (Qualcomm's), Vulkan (Turnip) | M1 (MoltenVK): 1, 7 threads, Vulkan |
|---|---|---|
| Lumines, demo | 91.2, 188.0, **199.4**, **209.1** | 113.8, 245.3, **114.6** |
| Peace Walker, title | 66.5, 227.8, **368.6**, **344.8** | 104.2, 416.2, **307.6** |
| Midnight Club 3, profile menu | 30.3, 71.1, **45.9**, **49.7** | 39.9, 109.9, **55.0** |
| Midnight Club 3, night race | 22.5, 53.5, **32.2**, **33.8** | 30.3, 50.7, **38.2** |
| Liberty City Stories, city | 39.2, 77.2, **59.8**, **63.7** | 47.5, 111.9, **72.2** |
| Liberty City Stories, woods | 39.3, 76.6, **73.4**, **74.7** | 50.8, 134.8, **89.6** |

Part 47 made the software renderer's seven threads much faster, and in the 3D scenes they're now ahead of the
Vulkan renderer at Native: there the emulation thread is the bound (Turnip's race 26.9 ms a frame, the software
renderer's 18.3), doing the transform and setup as before plus the recording, and waiting whenever the CPU or the GE
reads what the GPU drew (the race reads back 4 times a frame). The app shows the same: Liberty City Stories, driving
off from its new game's first mission, 50.6 frames a second at Native on Turnip against 60.0 in software. On the RP6
Vulkan's lead is in the 2D scenes, in drawing above 1x, and in leaving the drawing threads' cores idle. On the M1,
whose CPU draws fast, seven threads lead in every scene; there Lumines reads its 5551 sprites' blending, split
(30,284 draws in 300 frames against 4,891), at 114.6 against 311 with the GPU's blending, and Peace Walker's title
reads too.

What made it fast, in order: drawing on the GPU's rasterizer at all; keeping frame buffers on the GPU and reading back
only on demand; render to texture on the GPU (the copies above); copies taken only when their target changed; and
handing work to the GPU every 128 commands, so it draws while the CPU goes on (the race's wait from 6.8 to 1.6 ms a
frame on the M1). Next for speed: block transfers on the GPU, textures sampled across two targets (Brave Story's
bloom: "Bytes beside the pixels"), hoisting copies and uploads out of render passes (a tile-based GPU loads and
stores the whole picture at every pass break), and the CPU side (transform and setup), which bounds the 3D games now.

**Part 83's** slow games waited for the GPU's own pixels: a frame buffer's memory drawn at another row width (Colin
McRae, Dirt 2, Brave Story), palette indices over a frame buffer (Death Jr. II, Sonic Rivals, Activision Hits
Remixed: 31 to 61 finishes a frame), a 3D texture running past its picture into other frame buffers or past VRAM's end
(Death Jr. II, Castlevania), depth fills for PRIMs without depth (Darkstalkers); and Killzone's blur took a copy, a
render pass broken, for every quad. With moves across row widths, palettes on the GPU, rows cut where they aren't known,
and copies kept where a PRIM's texels miss the changes, those scenes went 2 to 8 times faster on the M1 (part 83's
table), and their finishes from 31-61 a frame to none or the CPU's own loads.

**Showing the frame from the GPU** (part 41: `GPU::picture()`, no finish a frame), the same harness on the RP6, frames
a second for the software renderer on 7 threads, the Vulkan renderer finishing every frame, and showing it from its
target: Lumines 117.5, 304.5, 263.5; Peace Walker 223.7, 410.0, 595.0; Midnight Club 3's menu 26.4, 53.5, 55.3 and
race 24.3, 38.1, 38.7; Liberty City Stories' park edge 49.4, 69.9, 68.2 and woods 51.4, 95.1, 92.7. A 2D game that
draws little (Lumines) loses a little: the frame's read-back waits for its drawing, 0.86 ms a frame against 0.37. The
others gain or stay level, and the pages stay the GPU's. (These runs' scene states were lost with a scratch folder
afterwards, and weren't made again; new ones come with upscaling.)

## Vulkan, and the custom driver

The Vulkan backend (`ares/psp/ge/gpu/vulkan.cpp`) gets Vulkan the way the host chose to load it: `GPU::vulkan(gipa,
error)` takes the host's `vkGetInstanceProcAddr` and loads every function it uses into its own tables (`PSP_VULKAN_
INSTANCE` and `PSP_VULKAN_DEVICE`), through that and the device's `vkGetDeviceProcAddr`. It never touches volk, whose
globals paraLLEl-RDP keeps for the N64, and with a `vkGetInstanceProcAddr` handed over it never opens the system's
`libvulkan` itself. So a custom driver the host loaded with libadrenotools (the app's Driver Manager: Turnip, or a
newer Qualcomm driver) is what the PSP renderer runs on, as it is for paraLLEl-RDP. Only when nothing is handed over
(the tests, `tools/psp-runner`) does the backend open the system's loader (`libvulkan.so` on Android,
`libvulkan.so.1` elsewhere, `libvulkan.1.dylib` on macOS: Homebrew's, `DYLD_LIBRARY_PATH=/opt/homebrew/lib`).

The hosts (part 41): both front ends' `loadVulkan` go through Granite's `Vulkan::Context::init_loader`, which runs
before every system starts, the PSP among them, and the host's `vulkanLoader()` hands what Granite resolved
(`Vulkan::Context::get_instance_proc_addr()`) to the PSP's system (`vulkanLoader`, beside its options), which gives
it to `GPU::vulkan`. On Android that's the custom driver's `vkGetInstanceProcAddr` when the Driver Manager has one
chosen (opened through libadrenotools), else the system loader's. The desktop hands one over too (part 36 said it
didn't): Phobos.app's MoltenVK on macOS (`GRANITE_VULKAN_LIBRARY` set to the bundle's `libMoltenVK.dylib`; a build
outside a bundle can be pointed at Homebrew's the same way), `libvulkan.so.1` on Linux, the system loader on
Windows.

The device: the first GPU with a graphics queue that isn't the CPU (lavapipe and SwiftShader only when asked for,
with `PSP_GPU_ON_CPU`), with dual-source blending and logic operations where it has them. A wait longer than five
seconds marks the device lost, as `VK_ERROR_DEVICE_LOST` does.

**A lost GPU**: the renderer says so once (`report`), and the software renderer draws from then on. What the GPU drew
since the last finish is lost (memory's VRAM keeps what was there before); the game goes on. Since part 41 the shown
frame doesn't finish, so that can be more than a frame: a render-to-texture result only ever sampled on the GPU stays
lost, and the software renderer samples what memory had, until the game draws it again. A lost device is rare, so no
finish is forced to bound it.

## In Phobos (part 41)

**The setting.** "PSP Renderer" in the app's Settings, Emulation, PlayStation Portable (beside Drawing Threads):
"Software (exact)", the default, "Vulkan (accurate)" or "Vulkan (fast)" (part 53), each described as it's chosen,
applied when a game starts. The setting keeps its saved values: 0 Software, 1 Vulkan (accurate, what Vulkan was
before), 2 Vulkan (fast); anything else is Software. The desktop program's menu has "PSP renderer: Software /
Vulkan (accurate) / Vulkan (fast) (next start)" (`psp.renderer`, the same values). Either hands the core its
"Renderer" option as the game loads ("Software", "Vulkan", "Vulkan (fast)"); `tools/psp-runner --renderer` takes
`Software`, `Vulkan` (or `Vulkan-accurate`) and `Vulkan-fast`.

**Starting.** As the PSP powers on with Vulkan chosen, the system (`System::startRenderer()`) makes the GPU renderer
on the host's loader and puts it through a start-up check (`GPU::check()`, `ge/gpu/check.cpp`), in a machine of its
own (4 MiB of memory, a GE, nothing of the game's): 48 flat and 48 textured random sprites into an 8888 and a 5650
frame buffer, clear-mode sprites, and 24 triangles, half of them blended, drawn by the GPU and by the software
renderer. The sprites' bytes must be the same, as `tests/psp/gpu.cpp` has them; of the triangles' pixels, at most one
in 50 may have a channel more than 8 levels apart. A GPU that doesn't start, draws wrong or stops answering fails it.
Then the software renderer draws instead, and the system says so once: in the log ("The Vulkan renderer couldn't
start (why): the software renderer draws instead"), and to the front end (`notice()`), which the app shows as a
toast and the desktop as a message. A renderer that passed says on which device ("the Vulkan renderer draws, on
Vulkan: Turnip Adreno (TM) 740"); one that failed isn't tried again until the next game.

**A lost device** later (a wait past five seconds, `VK_ERROR_DEVICE_LOST`): the renderer stops, the software
renderer draws from the next PRIM on, and the system says so once the same way ("The Vulkan renderer stopped: ...").

**The frame shown.** Both hosts take a frame as pixels in memory, so the choice was between reading the shown frame
buffer back from the GPU and finishing everything (memory's VRAM, then `Kernel::picture()` as for the software
renderer). The shown frame is read straight from its target (`GPU::picture()`: the shown rectangle alone, after
what's recorded, narrowed and widened as the PSP's display would see it): no finish, so the pages stay the GPU's
and the next frame doesn't fill them again. Where the target can't give it (stale, too few rows, pages another's,
memory's newer bytes in it), `Kernel::picture()` shows memory's, which finishes first. Measured: "Speed".

**Save states** stay exact: saving finishes the renderer (memory's VRAM has everything), loading has it forget its
copies.

**Measured in the app**, the RP6 (Adreno 740), the app's own stats (frames a second, capped at 60, and the
milliseconds a frame of emulation), each a short session:

| Scene | Vulkan, custom driver (Turnip, StevenMXZ v26.3.0-R5) | Vulkan, system driver (Qualcomm's) | Software |
|---|---|---|---|
| Lumines, demo | 60.0, 4.6 ms | 60.0, 4.7 ms | - |
| Peace Walker, title | 60.0, 2.2 ms | 60.0, 2.7 ms | - |
| Midnight Club 3, night city title | 54.3, 18.4 ms | 49.6, 20.2 ms | 35.6, 28.0 ms |
| Midnight Club 3, quick race | 39.0, 25.6 ms | 36.0, 27.7 ms | 29.0, 34.5 ms |

(The custom driver's column is the build before "Bytes beside the pixels", the others after it. The quick race
isn't the same race each time, so its numbers differ by a few frames a second for that too. The software renderer
wasn't measured in the app in the 2D scenes: the harness has it at 117.5 and 223.7, past the cap.) Both drivers
pass the start-up check and draw every scene right; Turnip is a little faster in the 3D ones. Neither failed, so
the app's toast for a fallback wasn't seen on the RP6; the desktop's fallback was (below), and
`tests/psp/gpu.cpp`'s lost GPU covers the renderer's side.

In fast mode (part 53, Turnip, the release build): Midnight Club 3's title 60.0 and 16 ms, a quick race 51-53 and
19 ms; Liberty City Stories' 3D city 60.0, 11-13 ms; Vice City Stories' opening 60.0, 13-16 ms; Burnout Legends' car
select and a race 60.0, 11-13 ms; WipEout's menus, Peace Walker's title and Ridge Racer 2's title 60.0, 4-5 ms;
MotorStorm: Arctic Edge's title scene 60.0, 9 ms. All drew right, none fell back.

The other 19 games, booted and pressed through to their menus on Vulkan with the custom driver: no crash in any;
18 at 59.3-60 frames a second, from 0.9 to 13.3 ms a frame. Brave Story's title drew right but at 18.6 frames a second
(64 ms a frame, the software renderer 9.5): its display list beside the frame buffer ("Bytes beside the pixels"),
fixed in part 41, after which it runs at 59.5 (13.5 ms a frame). Ace Combat: Joint Assault, MotorStorm: Arctic
Edge and Killzone stay black as they do with the software renderer (the core's, not the renderer's). The desktop
program (the M1, MoltenVK) draws Lumines on the GPU at 60 frames a second, and with Vulkan made to fail (a loader
with no driver) says why once ("The Vulkan renderer couldn't start (no Vulkan instance)") and draws with the
software renderer.

## The plan

1. **Vulkan at native resolution** (part 36, done): the milestone above, measured on the M1 and the RP6.
2. **In Phobos** (part 41, done): the setting, the host's loader, the start-up check, the fallbacks, the frame shown
   from the GPU, measured in the app with the system and a custom driver.
3. **Upscaling** (part 44, done): an internal resolution from 1 (exact) to 10 times the PSP's, and presenting the
   target's image on Android's window without reading it back.
3a. **Speed** (part 52, done): the renderer's own waste found with a profile and cut, both modes; the CPU's transform
   (Vulkan (fast), part 53); a pipeline cache kept on disk (part 54); still to do, block transfers on the GPU.
4. **Accuracy**: shader blending (part 45, done: blending, dithering, logic operations, write masks and 16-bit
   formats as the PSP's, on every Vulkan GPU); the depth taken between frame buffers over one depth buffer, and put
   into memory for a texture read through VRAM's depth views (part 90); the frame buffer's alpha set from its stencil
   where operations changed the stencil without it (part 93); still to do, depth read back for the CPU's loads and
   taken between depth buffers of other row widths, the corners' depths whole numbers as the GE's, block transfers
   between targets on the GPU, textures decoded on the GPU.
5. **OpenGL** (parked 2026-10-08): not worth a second HW backend yet; Software is the non-Vulkan path. Revisit only if telemetry shows need.
6. **Vulkan (fast)** (part 53, done): the GPU's transform and lighting for 3D, the GE's rules for which triangles are
   drawn, the GPU's blending; its pipelines kept on disk (part 54); still to do, the bones in a block of their own
   (so that Peace Walker's small skinned PRIMs could go to the GPU too, and every 3D PRIM take one path), less for
   Qualcomm's own driver's GPU to do (fast mode's waits there grow), and textures decoded on the GPU (palettes,
   swizzling, DXT: about 0.4 ms a frame of the CPU's in the race since part 52, so later).

## Measuring: the statistics switches

The renderers' benchmark counters (the former `docs/psp-gpu-stats.md`, folded in here) change
nothing about what is drawn; every mode is off unless the environment names it.

- **`PHOBOS_GPU_STATS=1`** counts, per command kind (Draw, Upload, Readback, Copy, Present,
  Shot, Mesh, Move, Depth, Alpha) and per target, in the runner's report; **`=time`** adds each
  kind's GPU time from timestamps (about 3% of a 5x frame on llvmpipe, so only shares are quoted
  from it); **`=draws`** adds one CSV line a draw beside the report (`<report>.draws.csv`: ms,
  triangles, target, scale, pass, pipeline fingerprint, depth write, shown, copied; about 2.5%
  overhead, so its absolute times are inflated). The runner's `--frame-times FILE` writes each
  frame's host time in milliseconds as the frame ends. Full field descriptions:
  `tools/psp-runner/README.md`.
- **On a device**, the app reads `debug.phobos.psp.renderer`, `.resolution`, `.gethreads`,
  `.geoverlap`, `.gpustats`, `.slowlog` and `.failcheck` (adb `setprop`, as a game starts);
  `docs/psp-core.md` records them and what each measures.
- What the counters do not measure: the fragment coverage of Draw and Mesh (their `area` is
  `null`; `writes_depth` is a precondition for paying hidden fragments, not proof any fragment is
  hidden), the hidden-fragment share itself (the occlusion-query design is written but unbuilt),
  and the device — host figures above say nothing about an RP6-class phone's tile-based GPU,
  which prices fill, passes and bandwidth differently. The heavy-window findings they produced
  (draws dominate; two shown-and-copied 512x512 targets take 97.8% of draw time; the
  depth-writing pipelines and the blended tail) are in the git history of the deleted note and in
  `docs/psp-core.md`.
