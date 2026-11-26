# SPDX-FileCopyrightText: 2026 Phobos contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The Nintendo 64 (NUS-001) diorama: console, cartridge, controller and cable.

The console is a single continuous quad-topology shell. Its details - the
black front fascia, the four controller sockets, the cartridge bay, the vent
grille and the POWER/RESET wells - are cut into the shell with bmesh
``inset_region`` plus ``bmesh.ops.translate`` and per-face ``material_index``,
instead of separate boxes and rings pasted on the surface; the memory-expansion
cover is a separate lid seated inside an inset border. The controller is one
shell cut with real edge loops: the part-line seam is a groove, the D-pad,
stick, Start and face buttons each sit on the floor of a circular well whose
mouth is snapped to a true circle, and no detail floats on the deck. The cable
is a smooth draped cord that leaves the top of the pad through a moulded boot,
arcs in front of the console and plugs into port 4 (px = +78), the nearest
socket, without cutting through the controller shell or the console chassis.

The module contract is unchanged: ``ROOT``/``OUTPUT``/``PREVIEW_*`` names,
``build(mats, stage)``, one ``n64_diorama`` root, seven single-sided materials,
no images/cameras/lights in the GLB, and the shared CRT from ``stage(tv_mats)``.
"""
import math

import bpy
import bmesh
from mathutils import Matrix, Vector

from ..common import (bake_place, bake_matrix, cylinder, dome, new_obj, place,
                      ring_solid, rounded_box, rounded_solid, rr_loop, spline,
                      text_mesh, tube)
from ..palette import SCREEN, SCREEN_GLOW

ROOT = "n64_diorama"
OUTPUT = "android/app/src/main/assets/carts/consoles/n64.glb"
PREVIEW_PREFIX = "n64-"
PREVIEW_RES = (1000, 765)
# The shared rig's default angles put the CRT between the camera and the
# console's front panel. This set frames the hardware like the reference hero
# shot: low front-left for the lockup and ports, then the full set.
PREVIEW_TARGET = (-70.0, -110.0, 150.0)
PREVIEW_CAMERAS = (
    ("front", (-160.0, -1290.0, 370.0)),
    ("three-quarter", (-820.0, -1010.0, 530.0)),
    ("angle-120", (-1230.0, 740.0, 650.0)),
    ("close-up-front", (-190.0, -620.0, 150.0), (-190.0, -126.0, 45.0)),
)
STAGE = "diorama"

# ---------------------------------------------------------------------------
# palette (linear RGB; the renders go through AgX) — this console's own.
# The seven-material contract cannot carry the N64's two dark greys and four
# button colours separately: the console shell/panel share `dark`, and the N64
# button sequence maps to accent/accent_light/metal/glass.
# ---------------------------------------------------------------------------
SHELL = (0.430, 0.424, 0.398, 1.0)     # warm light-grey controller/cart plastic
DARK = (0.040, 0.039, 0.037, 1.0)      # warm charcoal console shell and CRT
ACCENT = (0.020, 0.070, 0.520, 1.0)    # N64 blue (A, logo leg)
ACCENT_LIGHT = (0.018, 0.300, 0.060, 1.0)  # N64 green (B, logo diagonal)
METAL = (0.550, 0.280, 0.020, 1.0)     # satin yellow (C cluster; brass TV badge)
GLASS = (0.380, 0.010, 0.008, 1.0)     # red lens (POWER LED, Start, logo segment)

PALETTE = {
    "shell": (SHELL, 0.50, 0.0, None, 0.0),
    "dark": (DARK, 0.45, 0.0, None, 0.0),
    "accent": (ACCENT, 0.30, 0.0, None, 0.0),
    "accent_light": (ACCENT_LIGHT, 0.30, 0.0, None, 0.0),
    "metal": (METAL, 0.38, 0.30, None, 0.0),
    "glass": (GLASS, 0.07, 0.0, (0.60, 0.020, 0.014, 1.0), 1.0),
    "screen": (SCREEN, 0.06, 0.0, SCREEN_GLOW, 1.0),
}

# ---------------------------------------------------------------------------
# local coordinates: width X, up Z, front -Y, feet on Z=0
# ---------------------------------------------------------------------------
N64_W, N64_D = 260.0, 190.0
N64_AT = (-225.0, -200.0, 0.0)
N64_CTRL_AT = (-35.0, -335.0, 0.0)
N64_CTRL_ROT = -26.0

CTRL_W, CTRL_D, CTRL_H = 156.0, 158.0, 40.0  # depth matches CTRL_OUTLINE and the top-down photo

# material slot indices on the multi-material shell / controller meshes
MAT_SHELL = 0
MAT_DARK = 1
MAT_ACCENT = 2
MAT_ACCENT_LIGHT = 3
MAT_METAL = 4
MAT_GLASS = 5


# ---------------------------------------------------------------------------
# helpers
# ---------------------------------------------------------------------------
def _clamp(v, lo=0.0, hi=1.0):
    return max(lo, min(hi, v))


def _smooth(t):
    t = _clamp(t)
    return t * t * (3.0 - 2.0 * t)


def n64_top(x, y):
    """The photographed top: domed deck with a recessed slot-and-vent bay."""
    s = _smooth((y + 90.0) / 135.0)
    h = 46.0 + 30.0 * s
    h += 3.0 * (1.0 - (x / 130.0) ** 2) * s
    h -= 18.0 * _smooth((y - 55.0) / 40.0)
    # The cartridge slot and vent grille sit in a shallow well, not on the
    # crown: both sides and the front of the well step down from the deck.
    bay_x = max(0.0, 1.0 - (abs(x) / 96.0) ** 4)
    bay_y = max(0.0, 1.0 - ((y - 26.0) / 68.0) ** 4)
    h -= 12.0 * bay_x * bay_y
    # The front corner lobes are a little lower than the deck between them.
    h -= 4.0 * _smooth((abs(x) - 92.0) / 26.0) * (1.0 - _smooth((y + 20.0) / 70.0))
    h += 0.3 * math.cos(math.pi * x / 260.0) * math.cos(math.pi * y / 190.0) ** 2
    return h


def _top_slope(x, y):
    return math.atan2(n64_top(x, y + 0.5) - n64_top(x, y - 0.5), 1.0)


def _ellipse_loop(rx, ry, seg):
    return [(rx * math.cos(2.0 * math.pi * i / seg),
             ry * math.sin(2.0 * math.pi * i / seg)) for i in range(seg)]


def _ob_from_bm(name, bm, materials, smooth=True):
    """Create one object carrying several material slots; faces keep
    ``material_index`` so a single mesh can hold several material regions."""
    for f in bm.faces:
        f.smooth = smooth
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    for m in materials:
        me.materials.append(m)
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    return ob


def _face_center(f):
    c = Vector((0.0, 0.0, 0.0))
    for v in f.verts:
        c += v.co
    return c / len(f.verts)


def _inset_recess(bm, faces, thickness, center_idx, rim_idx, inward, label):
    """Inset ``faces``, colour the inset *centres* ``center_idx`` and the new
    border ring ``rim_idx``, then translate the centres by ``inward`` to cut a
    real recess. Returns the number of centre faces carved (logged so a silent
    skip is impossible)."""
    if not faces:
        print(f"[n64] {label}: 0 faces matched - selection too tight")
        return 0
    res = bmesh.ops.inset_region(bm, faces=faces, thickness=thickness,
                                 depth=0.0, use_even_offset=True)
    for f in faces:          # input faces persist as the inset centres
        f.material_index = center_idx
    for f in res["faces"]:   # newly appended border ring
        f.material_index = rim_idx
    if inward.length > 0.0:
        seen = set()
        verts = []
        for f in faces:
            for v in f.verts:
                if v.index not in seen:
                    seen.add(v.index)
                    verts.append(v)
        bmesh.ops.translate(bm, verts=verts, vec=inward)
    print(f"[n64] {label}: {len(faces)} faces carved")
    return len(faces)


# ---------------------------------------------------------------------------
# console shell: ONE continuous quad-topology mesh with details carved in
# ---------------------------------------------------------------------------
def _build_console_shell(mats):
    shell, dark = mats["shell"], mats["dark"]

    # Single domed shell for the whole console body (no lower/upper split).
    ob = rounded_solid(
        "n64_console_shell", N64_W, N64_D, 40.0, n64_top, 0.0, shell,
        top_edge=6.0, bottom_edge=4.0, seg=48, rings=24, edge_rings=6,
        bottom_rings=6)
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    # rounded_solid already linked a single-material object; drop it so only
    # the multi-material shell below reaches the scene.
    me = ob.data
    bpy.data.objects.remove(ob, do_unlink=True)
    bpy.data.meshes.remove(me)
    bm.faces.ensure_lookup_table()
    for f in bm.faces:
        f.material_index = MAT_SHELL

    # ---- front wall: subdivide into a grid so each controller socket can be
    # carved as a local inset recess instead of relying on one big face ----
    panel_faces = [f for f in bm.faces
                   if f.normal.y < -0.75 and _face_center(f).y < -86.0
                   and 4.0 < _face_center(f).z < 50.0]
    pedges = set()
    for f in panel_faces:
        pedges.update(f.edges)
    bmesh.ops.subdivide_edges(bm, edges=list(pedges), cuts=8, use_grid_fill=True)
    bm.faces.ensure_lookup_table()
    panel_faces = [f for f in bm.faces
                   if f.normal.y < -0.75 and _face_center(f).y < -86.0
                   and 4.0 < _face_center(f).z < 50.0]
    carved = _inset_recess(bm, panel_faces, thickness=0.8,
                           center_idx=MAT_DARK, rim_idx=MAT_SHELL,
                           inward=Vector((0.0, -3.0, 0.0)),
                           label="front fascia")

    # ---- four controller sockets carved into the fascia (shell rim, dark well) ----
    port_centers = []
    for px in (-78.0, -42.0, 42.0, 78.0):
        py, pz = -94.0, 28.0
        port_centers.append((px, pz))
        # socket mouth: circular set of (subdivided) panel faces centred on each port
        mouth = [f for f in panel_faces
                 if (_face_center(f).x - px) ** 2 + (_face_center(f).z - pz) ** 2 <= (11.0) ** 2]
        carved += _inset_recess(bm, mouth, thickness=1.1,
                                center_idx=MAT_DARK, rim_idx=MAT_SHELL,
                                inward=Vector((0.0, -2.6, 0.0)),
                                label=f"socket px={px}")

    # ---- POWER / RESET wells recessed into the front below the fascia ----
    for px, pw, pd in ((-84.0, 30.0, 18.0), (84.0, 24.0, 16.0)):
        well_faces = [f for f in bm.faces
                      if f.normal.y < -0.7
                      and _face_center(f).y < -82.0 and _face_center(f).y > -100.0
                      and abs(_face_center(f).z - 10.0) < 9.0
                      and abs(_face_center(f).x - px) < pw * 0.5 + 2.0]
        carved += _inset_recess(bm, well_faces, thickness=0.6,
                                center_idx=MAT_DARK, rim_idx=MAT_SHELL,
                                inward=Vector((0.0, -2.2, 0.0)),
                                label=f"well px={px}")

    # ---- top deck: inset border around the memory-expansion cover ----
    top_faces = [f for f in bm.faces if f.normal.z > 0.7]
    mem_faces = [f for f in top_faces
                 if abs(_face_center(f).x - 0.0) < 30.0 and abs(_face_center(f).y + 30.0) < 24.0
                 and _face_center(f).z > 40.0]
    carved += _inset_recess(bm, mem_faces, thickness=0.6,
                            center_idx=MAT_DARK, rim_idx=MAT_SHELL,
                            inward=Vector((0.0, 0.0, 0.0)),
                            label="memory cover")

    # ---- cartridge bay: recessed slot well in the top rear deck ----
    bay_faces = [f for f in top_faces
                 if abs(_face_center(f).x) < 82.0 and 28.0 < _face_center(f).y < 56.0
                 and _face_center(f).z > 44.0]
    carved += _inset_recess(bm, bay_faces, thickness=0.8,
                            center_idx=MAT_DARK, rim_idx=MAT_SHELL,
                            inward=Vector((0.0, 0.0, -3.0)),
                            label="cartridge bay")

    # ---- vent grille: recessed band behind the cartridge slot ----
    vent_faces = [f for f in top_faces
                  if abs(_face_center(f).x) < 74.0 and -20.0 < _face_center(f).y < 10.0
                  and _face_center(f).z > 44.0]
    carved += _inset_recess(bm, vent_faces, thickness=0.6,
                            center_idx=MAT_DARK, rim_idx=MAT_SHELL,
                            inward=Vector((0.0, 0.0, -1.6)),
                            label="vent grille")

    print(f"[n64] console shell carved faces total: {carved}")
    bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces))
    ob = _ob_from_bm("n64_console_shell", bm, [shell, dark], smooth=True)

    world = Matrix.Translation(Vector(N64_AT))
    bake_matrix(ob, world)
    return {
        "ob": ob,
        "bm_face_count": len(ob.data.polygons),
        "ports": [world @ Vector((x, -95.0, 16.0)) for x in (-78.0, -42.0, 42.0, 78.0)],
    }


# ---------------------------------------------------------------------------
# front lockup, cartridge, rear/bottom details (separate small objects seated
# flush on the carved shell - typography and removable parts, not floating
# geometry boxes)
# ---------------------------------------------------------------------------
def _build_n64_logo(objs, mats, cx, cy, cz, scale=1.0):
    """The four-colour N, hand-built from four prisms (our reproduction)."""
    accent, green, yellow, red = (mats["accent"], mats["accent_light"],
                                  mats["metal"], mats["glass"])
    leg_w = 3.8 * scale
    leg_h = 15.0 * scale
    depth = 1.4
    objs.append(rounded_box("n64_logo_left", leg_w, depth, leg_h, 0.5, 2, accent,
                            center=(cx - 6.5 * scale, cy, cz)))
    objs.append(rounded_box("n64_logo_upper", leg_w, depth, leg_h * 0.52, 0.5, 2,
                            yellow, center=(cx + 6.5 * scale, cy, cz + leg_h * 0.24)))
    objs.append(rounded_box("n64_logo_lower", leg_w, depth, leg_h * 0.52, 0.5, 2,
                            red, center=(cx + 6.5 * scale, cy, cz - leg_h * 0.24)))
    diag = rounded_box("n64_logo_diag", leg_w, depth, 20.0 * scale, 0.5, 2, green)
    bake_place(diag, (cx, cy, cz), rot_y=math.radians(-48.0))
    objs.append(diag)


def _build_front_detail(mats, objs, n64_top):
    shell, dark = mats["shell"], mats["dark"]

    # wordmark above the four-colour N, seated flush on the dark fascia
    word = text_mesh("n64_wordmark", "NINTENDO 64", 7.2, 0.5, 0.12, shell,
                     resolution_u=8, bevel_resolution=2)
    bake_place(word, (0.0, -98.8, 45.5), rot_x=math.radians(90.0))
    objs.append(word)
    _build_n64_logo(objs, mats, 0.0, -98.7, 31.0, scale=1.15)

    # port numerals below each socket (light shell ink on the dark panel)
    for idx, px in enumerate((-78.0, -42.0, 42.0, 78.0)):
        num = text_mesh("n64_port_number", str(idx + 1), 3.2, 0.3, 0.06, shell,
                        resolution_u=4, bevel_resolution=1)
        bake_place(num, (px, -97.6, 6.5), rot_x=math.radians(90.0))
        objs.append(num)

    # red POWER LED lens in a dark recess, below the panel on the left
    objs.append(rounded_box("n64_led", 8.0, 1.3, 3.0, 1.3, 3, mats["glass"],
                            center=(-26.0, -97.4, 7.0)))


def _build_top_detail(mats, objs):
    shell, dark = mats["shell"], mats["dark"]

    # POWER slider and RESET button: dark caps seated on the top deck.
    for name, px, cap_w, cap_d in (
            ("power", -84.0, 20.0, 9.0), ("reset", 84.0, 13.0, 9.0)):
        top = n64_top(px, -58.0)
        slope = _top_slope(px, -58.0)
        cap = rounded_box("n64_" + name + "_switch", cap_w, cap_d, 5.0, 2.2, 4, dark)
        bake_place(cap, (px, -58.0, top + 0.9), rot_x=slope)
        objs.append(cap)
        label = text_mesh("n64_" + name + "_label", name.upper(), 3.2, 0.35, 0.06,
                          shell, resolution_u=4, bevel_resolution=1)
        bake_place(label, (px, -69.0, n64_top(px, -69.0) + 0.2), rot_x=slope)
        objs.append(label)

    # memory-expansion cover and its little latch, seated in the inset border.
    mx, my = 0.0, -30.0
    mtop = n64_top(mx, my)
    mslope = _top_slope(mx, my)
    cover = rounded_box("n64_memory_cover", 56.0, 44.0, 2.2, 6.0, 4, dark,
                        center=(mx, my, mtop + 1.0))
    bake_place(cover, (mx, my, mtop + 1.0), rot_x=mslope)
    objs.append(cover)
    lid = rounded_box("n64_memory_lid", 26.0, 18.0, 1.4, 3.0, 3, dark)
    bake_place(lid, (mx, my - 6.0, mtop + 2.0), rot_x=mslope)
    objs.append(lid)
    latch = rounded_box("n64_memory_latch", 9.0, 5.0, 2.0, 1.2, 3, shell)
    bake_place(latch, (mx, my + 17.0, mtop + 2.1), rot_x=mslope)
    objs.append(latch)
    label = text_mesh("n64_memory_label", "MEMORY EXPANSION", 2.5, 0.3, 0.04, shell,
                      resolution_u=4, bevel_resolution=1)
    bake_place(label, (mx, my - 21.0, n64_top(mx, my - 21.0) + 1.5), rot_x=mslope)
    objs.append(label)

    # top vent grille: twenty angled fins set in the recessed vent band.
    vy = -6.0
    vtop = n64_top(0.0, vy)
    vslope = _top_slope(0.0, vy)
    for i in range(20):
        vx = -70.0 + 7.35 * i
        z = n64_top(vx, vy) + 0.55
        fin = rounded_box("n64_vent_fin", 4.0, 29.0, 0.8, 0.3, 2, dark)
        bake_place(fin, (vx, vy, z), rot_x=vslope, rot_z=math.radians(9.0))
        objs.append(fin)

    # NINTENDO oval badge on the rear deck, behind the cartridge slot.
    bx, by = 52.0, 86.0
    btop = n64_top(bx, by)
    bslope = _top_slope(bx, by)
    badge = ring_solid("n64_badge_oval", _ellipse_loop(27.0, 8.0, 48),
                       _ellipse_loop(24.0, 5.6, 48), 0.0, 0.8, dark)
    bake_place(badge, (bx, by, btop + 0.15), rot_x=bslope)
    objs.append(badge)
    bword = text_mesh("n64_badge_word", "NINTENDO", 3.2, 0.3, 0.05, dark,
                      resolution_u=4, bevel_resolution=1)
    bake_place(bword, (bx, by, btop + 0.35), rot_x=bslope)
    objs.append(bword)

    # side vents (five slots a side, near the rear)
    for side in (-1, 1):
        for k in range(5):
            objs.append(rounded_box(
                "n64_side_vent", 0.9, 13.0, 3.2, 0.9, 3, dark,
                center=(side * 130.2, 42.0 + k * 9.0, 48.0)))

    # ---- cartridge slot, flap, cartridge ----
    sy = 42.0
    stop = n64_top(0.0, sy)
    objs.append(ring_solid(
        "n64_slot_rim", rr_loop(162.0, 34.0, 10.0, 24),
        rr_loop(148.0, 22.0, 6.0, 24), stop - 1.0, stop + 2.2, dark))
    objs.append(rounded_box("n64_slot_liner", 146.0, 30.0, 1.4, 2.5, 3, dark,
                            center=(0.0, sy, stop + 0.6)))
    cart = rounded_box("n64_cart", 116.0, 18.5, 76.6, 5.0, 6, shell,
                       center=(0.0, sy, stop + 6.4))
    objs.append(cart)
    # label recess and printed NINTENDO mark on the exposed front face
    objs.append(rounded_box("n64_cart_label_border", 106.0, 1.0, 46.0, 3.0, 3, dark,
                            center=(0.0, sy - 9.5, stop + 22.0)))
    objs.append(rounded_box("n64_cart_label", 100.0, 1.2, 40.0, 3.0, 3, shell,
                            center=(0.0, sy - 10.1, stop + 22.0)))
    clabel = text_mesh("n64_cart_wordmark", "NINTENDO", 3.2, 0.3, 0.05, dark,
                       resolution_u=4, bevel_resolution=1)
    bake_place(clabel, (0.0, sy - 10.9, stop + 35.0), rot_x=math.radians(90.0))
    objs.append(clabel)
    _build_n64_logo(objs, mats, 0.0, sy - 10.9, stop + 25.0, scale=0.48)
    # moulded ridge and seam lines across the cartridge
    objs.append(rounded_box("n64_cart_ridge", 116.8, 19.3, 2.0, 0.9, 3, shell,
                            center=(0.0, sy, stop + 40.0)))
    objs.append(rounded_box("n64_cart_groove", 100.0, 0.5, 0.9, 0.3, 2, dark,
                            center=(0.0, sy - 9.4, stop + 37.2)))
    # the retracted flap edge behind the cartridge, with its hinge rod
    flap = rounded_box("n64_flap", 144.0, 8.0, 2.0, 1.6, 3, shell)
    bake_place(flap, (0.0, sy + 13.0, stop + 2.0), rot_x=math.radians(24.0))
    objs.append(flap)
    objs.append(cylinder("n64_flap_hinge", 1.6, 140.0, 20, dark,
                         center=(0.0, sy + 17.0, stop + 1.6), axis='X'))


def _build_rear_bottom(mats, objs):
    shell, dark, metal = mats["shell"], mats["dark"], mats["metal"]

    # rear panel: multi-out, power jack, vents, label, screws
    objs.append(rounded_box("n64_rear_panel", 220.0, 4.0, 48.0, 5.0, 4, dark,
                            center=(0.0, 96.6, 32.0)))
    objs.append(rounded_box("n64_multiout", 62.0, 3.0, 16.0, 3.0, 3, dark,
                            center=(-55.0, 98.7, 38.0)))
    objs.append(rounded_box("n64_multiout_pins", 52.0, 1.4, 3.0, 0.6, 2, metal,
                            center=(-55.0, 99.6, 38.0)))
    objs.append(cylinder("n64_dc_jack", 9.0, 6.0, 32, dark,
                         center=(58.0, 98.7, 38.0), axis='Y'))
    objs.append(cylinder("n64_dc_ring", 10.5, 1.4, 32, dark,
                         center=(58.0, 99.6, 38.0), axis='Y'))
    for k in range(6):
        objs.append(rounded_box("n64_rear_vent", 34.0, 1.2, 2.4, 0.7, 2, dark,
                                center=(0.0, 98.9, 16.0 + k * 5.4)))
    objs.append(rounded_box("n64_rear_label", 42.0, 0.8, 17.0, 1.5, 2, shell,
                            center=(-8.0, 98.9, 24.0)))
    for sx in (-1, 1):
        for sz in (12.0, 52.0):
            objs.append(cylinder("n64_rear_screw", 2.2, 1.0, 20, metal,
                                 center=(sx * 100.0, 98.8, sz), axis='Y'))

    # bottom: four recessed feet, vent slots and the extension-connector plate
    for sx in (-1, 1):
        for sy in (-1, 1):
            objs.append(cylinder("n64_foot", 14.0, 5.0, 40, dark,
                                 center=(sx * 100.0, sy * 65.0, 2.5),
                                 bevel=1.4, bevel_seg=3))
    objs.append(rounded_box("n64_bottom_panel", 180.0, 120.0, 1.0, 4.0, 3, dark,
                            center=(0.0, 0.0, 4.4)))
    for k in range(8):
        objs.append(rounded_box("n64_bottom_vent", 9.0, 40.0, 1.0, 0.6, 2, dark,
                                center=(-70.0 + k * 20.0, 36.0, 3.8)))
    objs.append(rounded_box("n64_ext_connector", 64.0, 46.0, 1.2, 3.0, 3, dark,
                            center=(0.0, -28.0, 3.9)))
    objs.append(rounded_box("n64_bottom_label", 44.0, 1.0, 26.0, 2.0, 2, shell,
                            center=(0.0, 10.0, 3.9)))


# ---------------------------------------------------------------------------
# console assembly
# ---------------------------------------------------------------------------
def build_console(mats, location):
    shell_detail = []
    shell_info = _build_console_shell(mats)
    objs = [shell_info["ob"]]
    _build_front_detail(mats, shell_detail, n64_top)
    _build_top_detail(mats, shell_detail)
    _build_rear_bottom(mats, shell_detail)
    place(shell_detail, location)
    objs.extend(shell_detail)
    world = Matrix.Translation(Vector(location))
    return {
        "objs": objs,
        "ports": [world @ Vector((x, -95.0, 16.0)) for x in (-78.0, -42.0, 42.0, 78.0)],
    }


# ---------------------------------------------------------------------------
# three-prong controller: one shell, loop-cut, with the controls in wells
# ---------------------------------------------------------------------------
CTRL_OUTLINE = [
    (-58.0, 48.0), (58.0, 48.0),                    # top edge
    (70.0, 44.0), (76.0, 34.0), (78.0, 20.0), (78.0, 4.0), (76.0, -14.0),
    (72.0, -36.0), (66.0, -58.0), (58.0, -74.0), (48.0, -84.0), (40.0, -79.0),
    (44.0, -62.0), (43.0, -26.0),                   # right notch
    (20.0, -34.0), (19.0, -72.0), (15.0, -90.0), (8.0, -105.0), (0.0, -110.0),
    (-8.0, -105.0), (-15.0, -90.0), (-19.0, -72.0), (-20.0, -34.0),
    (-43.0, -26.0), (-44.0, -62.0),                 # left notch
    (-40.0, -79.0), (-48.0, -84.0), (-58.0, -74.0), (-66.0, -58.0),
    (-72.0, -36.0), (-76.0, -14.0), (-78.0, 4.0), (-78.0, 20.0),
    (-76.0, 34.0), (-70.0, 44.0),
]


# Recesses cut into the controller deck: (centre, mouth radius, depth). Every
# control sits on the floor of its own well, so nothing floats on the surface.
CTRL_WELLS = {
    "dpad": ((-48.0, 6.0), 14.8, 1.6),
    "stick": ((0.0, -28.0), 12.0, 2.4),
    "start": ((-4.0, 24.0), 8.4, 1.2),
    "b": ((16.0, 4.0), 9.2, 1.2),
    "a": ((32.0, -6.0), 9.2, 1.2),
    "c_up": ((42.0, 34.0), 7.6, 1.0),
    "c_left": ((28.0, 22.0), 7.6, 1.0),
    "c_right": ((56.0, 22.0), 7.6, 1.0),
    "c_down": ((42.0, 10.0), 7.6, 1.0),
}


def ctrl_floor(name):
    """Deck height of a well floor (0.35 mm below it seats the part)."""
    return CTRL_H - CTRL_WELLS[name][2] - 0.35


def _loop_cut(bm, axis, value):
    """Slice the whole shell with one axis-aligned plane (a real edge loop)."""
    if axis == "x":
        co, no = (value, 0.0, 0.0), (1.0, 0.0, 0.0)
    elif axis == "y":
        co, no = (0.0, value, 0.0), (0.0, 1.0, 0.0)
    else:
        co, no = (0.0, 0.0, value), (0.0, 0.0, 1.0)
    bmesh.ops.bisect_plane(
        bm, geom=list(bm.verts) + list(bm.edges) + list(bm.faces),
        plane_co=co, plane_no=no,
        clear_outer=False, clear_inner=False, dist=0.002)


def _deck_faces(bm):
    bm.faces.ensure_lookup_table()
    return [f for f in bm.faces
            if f.normal.z > 0.85 and _face_center(f).z > CTRL_H - 0.6]


def _well_region(bm, cx, cy, radius, tol=0.0):
    """Connected deck faces lying wholly inside the well circle.

    Fully-inside faces keep every vertex at or within the radius, so pulling
    the boundary out onto the circle cannot leave an interior vertex bulging
    through the mouth.  ``tol`` lets a caller re-select the region after the
    boundary has been snapped onto the circle, where float error puts those
    vertices a hair outside ``radius``.
    """
    r2 = (radius + tol) ** 2
    deck = [f for f in _deck_faces(bm)
            if all((v.co.x - cx) ** 2 + (v.co.y - cy) ** 2 <= r2
                   for v in f.verts)]
    if not deck:
        return []
    seed = min(deck, key=lambda f: (_face_center(f).x - cx) ** 2
               + (_face_center(f).y - cy) ** 2)
    deck_set = set(deck)
    region = {seed}
    stack = [seed]
    while stack:
        f = stack.pop()
        for e in f.edges:
            for lf in e.link_faces:
                if lf in deck_set and lf not in region:
                    region.add(lf)
                    stack.append(lf)
    return list(region)


def _round_mouth(bm, cx, cy, radius, max_chord=3.9):
    """Split boundary chords so the snapped mouth has no flat spot."""
    sel = _well_region(bm, cx, cy, radius)
    for _ in range(3):
        if not sel:
            return sel
        sel_set = set(sel)
        long_edges = {e for f in sel for e in f.edges
                      if sum(1 for lf in e.link_faces if lf in sel_set) == 1
                      and e.calc_length() > max_chord}
        if not long_edges:
            break
        bmesh.ops.subdivide_edges(bm, edges=list(long_edges), cuts=1,
                                  use_grid_fill=False)
        bm.faces.ensure_lookup_table()
        sel = _well_region(bm, cx, cy, radius)
    return sel


def _carve_well(bm, name):
    """Cut one circular recess into the loop-cut deck.

    The quad grid gives a ragged stair-step mouth, so the boundary ring is
    pulled onto the true circle first; the inset ring then becomes the dark
    well wall and the centre faces are translated down to the floor.
    """
    (cx, cy), radius, depth = CTRL_WELLS[name]
    sel = _round_mouth(bm, cx, cy, radius)
    if not sel:
        print(f"[n64] well {name}: 0 faces matched - selection too tight")
        return 0
    sel_set = set(sel)
    mouth = set()
    for f in sel:
        for e in f.edges:
            for lf in e.link_faces:
                if lf not in sel_set:
                    mouth.update(e.verts)
    for v in mouth:
        dx, dy = v.co.x - cx, v.co.y - cy
        r = math.hypot(dx, dy)
        if r > 1e-6:
            v.co.x = cx + dx / r * radius
            v.co.y = cy + dy / r * radius
    # Two boundary verts can land on the same point of the circle (sometimes
    # on an existing deck vertex); welding the whole mesh at 0.1 um merges
    # only exact duplicates and keeps the mouth a simple loop, so the inset
    # below cannot leave a zero-length edge in the finished shell.
    bmesh.ops.remove_doubles(bm, verts=list(bm.verts), dist=1e-4)
    bm.verts.ensure_lookup_table()
    bm.faces.ensure_lookup_table()
    sel = _well_region(bm, cx, cy, radius, tol=1e-3)
    if not sel:
        print(f"[n64] well {name}: lost its faces when welding the mouth")
        return 0
    sel_set = set(sel)
    for f in sel:
        for e in f.edges:
            for lf in e.link_faces:
                if lf not in sel_set:
                    for v in e.verts:
                        dx, dy = v.co.x - cx, v.co.y - cy
                        r = math.hypot(dx, dy)
                        if r > 1e-6:
                            v.co.x = cx + dx / r * radius
                            v.co.y = cy + dy / r * radius
    ring = bmesh.ops.inset_region(bm, faces=sel, thickness=1.15,
                                  depth=0.0, use_even_offset=True)
    for f in sel:
        f.material_index = MAT_SHELL
    for f in ring["faces"]:
        f.material_index = MAT_DARK
    floor = set()
    for f in sel:
        floor.update(f.verts)
    bmesh.ops.translate(bm, verts=list(floor), vec=(0.0, 0.0, -depth))
    print(f"[n64] well {name}: {len(sel)} faces carved "
          f"(r={radius:.1f}, d={depth:.1f}, floor z={CTRL_H - depth:.1f})")
    return len(sel)


def _build_controller_shell(mats):
    shell, dark = mats["shell"], mats["dark"]

    ob = _outline_prism_local("n64_controller", CTRL_OUTLINE, 0.0, CTRL_H,
                              shell, bevel=4.5, bevel_seg=5)
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    # drop the single-material object so only the multi-material shell remains
    me = ob.data
    bpy.data.objects.remove(ob, do_unlink=True)
    bpy.data.meshes.remove(me)
    bm.faces.ensure_lookup_table()
    for f in bm.faces:
        f.material_index = MAT_SHELL

    # Real edge loops across the whole shell: the deck stops being one n-gon
    # and every detail below is cut into the same continuous quad grid.
    step = 3.2
    x = -78.4
    while x < 78.4:
        _loop_cut(bm, "x", round(x, 4))
        x += step
    y = -110.4
    while y < 48.4:
        _loop_cut(bm, "y", round(y, 4))
        y += step
    for z in (16.4, 18.2):
        _loop_cut(bm, "z", z)

    # moulded part line: a real groove cut round the seam (dark floor)
    seam = [f for f in bm.faces
            if 16.5 < _face_center(f).z < 18.1 and abs(f.normal.z) < 0.35]
    if seam:
        ring = bmesh.ops.inset_region(bm, faces=seam, thickness=0.5,
                                      depth=-0.55, use_even_offset=True)
        for f in seam:
            f.material_index = MAT_DARK
        for f in ring["faces"]:
            f.material_index = MAT_DARK
        print(f"[n64] controller seam: {len(seam)} faces grooved")
    else:
        print("[n64] controller seam: 0 faces matched - selection too tight")

    carved = sum(_carve_well(bm, name) for name in CTRL_WELLS)
    print(f"[n64] controller wells: {carved} faces carved "
          f"over {len(CTRL_WELLS)} wells")

    bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces))
    ob = _ob_from_bm("n64_controller", bm, [shell, dark], smooth=True)
    return ob


def _outline_prism_local(name, pts, z0, z1, mat, bevel=0.0, bevel_seg=3,
                         smooth=True):
    """Closed prism over a top-view outline (local coords, no placement)."""
    bm = bmesh.new()
    top = [bm.verts.new((x, y, z1)) for x, y in pts]
    bot = [bm.verts.new((x, y, z0)) for x, y in pts]
    bm.faces.new(top)
    bm.faces.new(list(reversed(bot)))
    n = len(pts)
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new((bot[i], bot[j], top[j], top[i]))
    bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces))
    if bevel > 0.0:
        # profile=0.5 is a true circular fillet: without it bmesh's default
        # profile collapses the ring onto the edge and the "round" becomes a
        # raised plateau with a sheer 4.5 mm step.
        bmesh.ops.bevel(
            bm, geom=list(bm.verts) + list(bm.edges) + list(bm.faces),
            offset=bevel, segments=bevel_seg, affect='EDGES',
            clamp_overlap=True, profile=0.5)
    return _ob_from_bm(name, bm, [mat], smooth=smooth)


def _controller_logo(mats, objs):
    dark = mats["dark"]
    zb = CTRL_H
    # Wordmark on the clear deck below the cord boot; the old oval badge sat on
    # top of the B well, so it is gone rather than floating over a recess.
    word = text_mesh("n64_ctrl_wordmark", "NINTENDO", 2.4, 0.3, 0.05, dark,
                     resolution_u=5, bevel_resolution=1)
    bake_place(word, (0.0, 34.8, zb + 0.25))
    objs.append(word)


def build_controller(mats, location, rot_z):
    shell, dark, accent = mats["shell"], mats["dark"], mats["accent"]
    green, yellow, red = (mats["accent_light"], mats["metal"], mats["glass"])
    objs = []

    # One shell: the part-line groove and every control well are cut into it.
    objs.append(_build_controller_shell(mats))

    # ---- D-pad cross seated on the floor of its well ----
    zf = ctrl_floor("dpad")
    objs.append(rounded_box("n64_dpad_h", 26.0, 9.0, 3.6, 2.0, 5, dark,
                            center=(-48.0, 6.0, zf + 1.5), profile=0.5))
    objs.append(rounded_box("n64_dpad_v", 9.0, 26.0, 3.62, 2.0, 5, dark,
                            center=(-48.0, 6.0, zf + 1.52), profile=0.5))
    objs.append(cylinder("n64_dpad_dimple", 3.0, 0.7, 24, dark,
                         center=(-48.0, 6.0, zf + 3.3)))

    # ---- analog stick: base sits in the deep well, shaft rises to the cap ----
    zs = CTRL_H
    objs.append(cylinder("n64_stick_base", 10.0, 10.0, 48, dark,
                         center=(0.0, -28.0, zs + 1.95)))
    objs.append(cylinder("n64_stick_shaft", 8.0, 8.0, 48, shell,
                         center=(0.0, -28.0, zs + 10.4)))
    objs.append(cylinder("n64_stick_cap", 11.0, 3.2, 48, shell,
                         center=(0.0, -28.0, zs + 13.5), bevel=1.2,
                         bevel_seg=3, profile=0.5))
    for r in (8.0, 6.2, 4.4):
        objs.append(cylinder("n64_stick_ring", r, 0.35, 40, dark,
                             center=(0.0, -28.0, zs + 15.2)))

    # ---- Start (red) and A/B/C face buttons, each on its well floor ----
    def face_button(name, x, y, radius, height, mat, glyph, floor):
        objs.append(cylinder(name + "_bezel", radius + 1.2, 1.0, 48, dark,
                             center=(x, y, floor + 0.25)))
        objs.append(dome(name, radius, height, 40, 18, mat,
                         center=(x, y, floor + 0.65)))
        if glyph:
            size = radius * 0.72 if len(glyph) == 1 else 2.5
            t = text_mesh(name + "_glyph", glyph, size, 0.22, 0.03,
                          shell if mat is not red else dark, resolution_u=3,
                          bevel_resolution=1)
            bake_place(t, (x, y, floor + 0.65 + radius * height + 0.12))
            objs.append(t)

    face_button("n64_start", -4.0, 24.0, 6.0, 0.52, red, "START",
                ctrl_floor("start"))
    face_button("n64_b", 16.0, 4.0, 7.0, 0.52, green, "B", ctrl_floor("b"))
    face_button("n64_a", 32.0, -6.0, 7.0, 0.52, accent, "A", ctrl_floor("a"))
    c_positions = {
        "up": ((42.0, 34.0), 0.0),
        "left": ((28.0, 22.0), -90.0),
        "right": ((56.0, 22.0), 90.0),
        "down": ((42.0, 10.0), 180.0),
    }
    for name, ((x, y), rot) in c_positions.items():
        floor = ctrl_floor("c_" + name)
        objs.append(cylinder("n64_c_" + name + "_bezel", 6.4, 0.9, 40, dark,
                             center=(x, y, floor + 0.25)))
        objs.append(dome("n64_c_" + name, 5.2, 0.48, 36, 16, yellow,
                         center=(x, y, floor + 0.65)))
        tri = _triangle("n64_c_" + name + "_glyph", 1.7, 0.25, dark,
                        (x, y, floor + 3.35), rot_z=math.radians(rot))
        objs.append(tri)

    _controller_logo(mats, objs)

    # shoulder buttons on the top-left/top-right edge, seated on the rim
    for sx, name, rot in ((-56.0, "L", 12.0), (56.0, "R", -12.0)):
        zsh = CTRL_H - 2.2
        objs.append(rounded_box("n64_shoulder_" + name, 28.0, 10.0, 5.0, 2.6, 5,
                                shell, center=(sx, 46.0, zsh), profile=0.5))
        objs.append(rounded_box("n64_shoulder_gap_" + name, 26.0, 2.0, 1.0, 0.5,
                                2, dark, center=(sx, 49.0, zsh - 1.4), profile=0.5))

    # Z trigger under the centre prong (visible from the front/below)
    z = rounded_box("n64_z_trigger", 28.0, 20.0, 10.0, 5.0, 5, dark,
                    profile=0.5)
    bake_place(z, (0.0, -68.0, 7.0), rot_x=math.radians(-18.0))
    objs.append(z)

    # cord boot moulded into the rear of the deck: the cord leaves the top of
    # the pad here, above the shell, so the tube can never cut through it
    objs.append(cylinder("n64_cable_boot", 4.8, 8.0, 32, dark,
                         center=(0.0, 42.0, CTRL_H + 2.5), bevel=1.4,
                         bevel_seg=3, profile=0.5))

    m = place(objs, location, rot_z)
    return {"objs": objs,
            "cable_exit": m @ Vector((0.0, 43.0, CTRL_H + 6.0))}


def _triangle(name, size, depth, mat, location, rot_z=0.0):
    bm = bmesh.new()
    pts = [(0.0, size), (-size * 0.9, -size * 0.55), (size * 0.9, -size * 0.55)]
    lower = [bm.verts.new((x, y, 0.0)) for x, y in pts]
    upper = [bm.verts.new((x, y, depth)) for x, y in pts]
    bm.faces.new(upper)
    bm.faces.new(list(reversed(lower)))
    for i in range(3):
        j = (i + 1) % 3
        bm.faces.new((lower[i], lower[j], upper[j], upper[i]))
    bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces))
    ob = new_obj(name, bm, mat, smooth=False)
    bake_place(ob, location, rot_z=rot_z)
    return ob


# ---------------------------------------------------------------------------
# cable: smooth draped cord from the pad's cord boot to port 4 (px = +78)
# ---------------------------------------------------------------------------
def build_cable(mats, start, end):
    shell, dark = mats["shell"], mats["dark"]

    # A smooth draped arc: it starts above the deck inside the cord boot, arcs
    # out in front of the console, and ends inside the connector plug. The
    # plug (a separate part) is what seats in port 4, so the cord itself never
    # reaches the console's stepped front fascia and cannot clip it.
    p1 = start + Vector((-25.0, -25.0, 15.0))
    p2 = Vector((end.x + 30.0, end.y - 40.0, 60.0))
    p3 = Vector((end.x, end.y - 32.0, 40.0))
    p4 = Vector((end.x, end.y - 20.0, 20.0))
    cord_end = end + Vector((0.0, -8.0, 0.0))
    path = spline([start, p1, p2, p3, p4, cord_end], 128)
    objs = [tube("n64_cable", path, 2.4, 16, dark)]

    # real connector plug seated in port 4
    objs.append(rounded_box("n64_plug", 22.0, 16.0, 13.0, 3.0, 5, shell,
                            center=tuple(end + Vector((0.0, -3.0, 0.0))),
                            profile=0.5))
    objs.append(rounded_box("n64_plug_grip", 16.0, 2.2, 8.0, 0.8, 2, dark,
                            center=tuple(end + Vector((0.0, -11.0, 0.0))),
                            profile=0.5))
    for k in range(3):
        objs.append(cylinder("n64_plug_pin", 1.6, 1.0, 16, dark,
                             center=tuple(end + Vector((-5.5 + k * 5.5, 4.0, 0.0))),
                             axis='Y'))
    return objs


# ---------------------------------------------------------------------------
# entry point
# ---------------------------------------------------------------------------
def build(mats, stage):
    """Place the shared CRT, then the console, controller and cable."""
    if stage:
        # The N64's `metal` is the satin yellow of the C-button cluster, so the
        # shared CRT's trim (grille bars, knob caps, badge, vent fins) is given
        # the light-grey shell material instead: a silver/grey set, seven
        # materials in total.
        tv_mats = dict(mats)
        tv_mats["metal"] = mats["shell"]
        stage(tv_mats)
    console = build_console(mats, N64_AT)
    controller = build_controller(mats, N64_CTRL_AT, math.radians(N64_CTRL_ROT))
    build_cable(mats, controller["cable_exit"], console["ports"][3])
    return ROOT
