"""Parametric 3D-printable enclosure + desk stand for the Waveshare ESP32-S3-Touch-LCD-7.

Three parts (STL + STEP in out/):
  bezel.stl  front frame the glass rests on. Print face down.
  back.stl   back shell. Print back face down.
  stand.stl  desk cradle the closed case leans into (15 deg). Print base down.

The touch glass sits ON the front face of the bezel; the metal frame and PCB go through the bezel
opening. Four M3 screws through the back shell into the board's 8 mm F-F standoffs clamp the bezel
between the glass and the back shell, so nothing else holds the parts together.

Assembly: put the board through the bezel, plug in the USB-C cable, lay it in the notch on the LEFT
side (the hole is split by the seam), fit the back shell and screw it on.

Run (from this folder):
  .venv\\Scripts\\python case.py             build parts -> out/
  .venv\\Scripts\\python case.py --check     also load the board STEP and report collisions
  .venv\\Scripts\\python case.py --preview   also render PNG previews -> out/

Coordinates: front view with the UI upright. x right, y up, z toward the viewer. Origin is the
centre of the case, z = 0 at the front face of the bezel = the BACK of the glass. Sizes in mm.
"""

import argparse
import math
import os
import sys

from build123d import (
    Axis, Box, Cylinder, Part, Plane, Polygon, Pos, RectangleRounded, Rot,
    export_step, export_stl, extrude, import_step,
)

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "out")
BOARD_STEP = os.environ.get(
    "BOARD_STEP",
    r"D:\src\Electronics\ESP32-S3-Touch-LCD-7\hardware\dimensions\ESP32-S3-LCD-7.stp",
)

# ---------------------------------------------------------------- board
# Outline from Waveshare's drawing of the TOUCH version (docs.waveshare.com, "Dimensions"). The
# STEP/PDF in the vendor repo are the NON-touch version: same frame and PCB, but no cover glass.
GLASS_W, GLASS_H = 192.96, 110.76
ACTIVE_W, ACTIVE_H = 154.88, 86.72
ACTIVE_LEFT = 19.04            # glass edge to lit pixels (same on the right)
ACTIVE_BOTTOM = 13.04          # 11.00 at the top. Wider border is on the flex-cable side = UI bottom
GLASS_T = 2.0                  # only for --check and previews; not published
GLASS_DY = 4.5                 # glass centre above the case centre (top edge just inside the case)
# Centre of the 165.4 x 97.6 metal frame relative to the glass centre. Not dimensioned by
# Waveshare: derived from the active-area borders and the drawing's photo, about +/-0.5 mm.
FRAME_DX, FRAME_DY = 1.56, -1.70
BOARD_BACK_Z = -16.2           # tallest parts (JST headers) behind the back of the glass
TAB_XY = [(x + FRAME_DX, y + FRAME_DY + GLASS_DY) for x in (-63.26, 62.94) for y in (35.16, -30.49)]
TAB_BACK_Z = -6.3              # back face of the tab the standoff sits on
STANDOFF = 8.0                 # supplied F-F standoffs

# STEP -> case frame: rotate +90 deg about X, then shift.
STEP_SHIFT = (-1.65 + FRAME_DX, 2.38 + FRAME_DY + GLASS_DY, 1.40)

# ---------------------------------------------------------------- cable (measured on hardware)
PORT_FROM_LEFT = 40.0          # UART1 socket face -> left edge of the glass
PLUG_LEN = 30.0                # plug incl. strain relief
CABLE_D = 5.0
CABLE_HOLE_D = 6.5
CABLE_Y = GLASS_DY - GLASS_H / 2 + 51.0  # cable centre (plug bottom 45 mm above the glass bottom)
CABLE_Z = -9.0                 # cable centre behind the back of the glass = the seam

# ---------------------------------------------------------------- case
CASE_W, CASE_H = 200.0, 120.0  # outside
HOLE_W, HOLE_H = 172.0, 105.3  # opening in the bezel face for the frame and PCB
HOLE_DY = 5.0                  # opening above the case centre: leaves room for the stand lip
R_OUT = 8.0                    # outer corner radius (xy)
WALL = CASE_H / 2 - (HOLE_DY + HOLE_H / 2)  # 2.35: the top wall is flush with the opening's edge
FACE_T = 3.0                   # bezel face the glass rests on
BACK_T = 2.4
BACK_CLR = 1.0                 # tallest part to inner back wall
SEAM = CABLE_Z
LIP_H = 4.0                    # back-shell lip that locates the bezel
LIP_T = 1.0
FIT = 0.2                      # lip to bezel gap

SCREW_LEN = 6.0                # M3 screw into the standoff
SCREW_ENGAGE = 3.0             # thread length wanted inside the standoff
BOSS_D = 9.0
SCREW_HOLE_D = 4.0             # loose on purpose: takes up the FRAME_DX/DY uncertainty
HEAD_D = 7.0                   # counterbore for an M3 cap/pan head

# ---------------------------------------------------------------- stand
TILT = 15.0                    # degrees back from vertical
STAND_W = 140.0
STAND_T = 3.0                  # cradle wall
STAND_CLR = 0.4
STAND_LIP = 8.0                # front lip height (must stay below the glass, 9.1 up)
STAND_BACK = 65.0              # back rest height along the case back
STAND_BASE_T = 4.0
STAND_DEPTH = 110.0            # front-to-back footprint
STAND_WINDOW = 100.0           # open middle of the back rest (vents, less plastic)

# ---------------------------------------------------------------- derived
plug_end_x = -GLASS_W / 2 + PORT_FROM_LEFT - PLUG_LEN
OX0, OX1, OY0, OY1 = -CASE_W / 2, CASE_W / 2, -CASE_H / 2, CASE_H / 2
HX0, HX1 = -HOLE_W / 2, HOLE_W / 2
HY0, HY1 = HOLE_DY - HOLE_H / 2, HOLE_DY + HOLE_H / 2
IX0, IX1, IY0, IY1 = OX0 + WALL, OX1 - WALL, OY0 + WALL, OY1 - WALL  # hollow inside
R_IN = R_OUT - WALL
Z_FRONT = 0.0
Z_BACK_IN = BOARD_BACK_Z - BACK_CLR
Z_BACK = Z_BACK_IN - BACK_T
BOSS_TOP = TAB_BACK_Z - STANDOFF


def box(x0, x1, y0, y1, z0, z1) -> Part:
    return Pos((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2) * Box(x1 - x0, y1 - y0, z1 - z0)


def rbox(x0, x1, y0, y1, z0, z1, r) -> Part:
    sk = RectangleRounded(x1 - x0, y1 - y0, r)
    return Pos((x0 + x1) / 2, (y0 + y1) / 2, z0) * extrude(sk, amount=z1 - z0)


def cyl_x(y, z, r, x0, x1) -> Part:
    return Pos((x0 + x1) / 2, y, z) * Rot(0, 90, 0) * Cylinder(r, x1 - x0)


def cyl_z(x, y, r, z0, z1) -> Part:
    return Pos(x, y, (z0 + z1) / 2) * Cylinder(r, z1 - z0)


def cable_hole() -> Part:
    return cyl_x(CABLE_Y, CABLE_Z, CABLE_HOLE_D / 2, OX0 - 1, IX0 + 1)


def make_bezel() -> Part:
    part = rbox(OX0, OX1, OY0, OY1, SEAM, Z_FRONT, R_OUT)
    part -= rbox(IX0, IX1, IY0, IY1, SEAM - 1, Z_FRONT - FACE_T, R_IN)
    part -= box(HX0, HX1, HY0, HY1, SEAM - 1, Z_FRONT + 1)
    # rabbet for the back shell lip
    g = LIP_T + FIT
    part -= rbox(IX0 - g, IX1 + g, IY0 - g, IY1 + g, SEAM - 1, SEAM + LIP_H + FIT, R_IN + g)
    part -= cable_hole()
    return part


def make_back() -> Part:
    part = rbox(OX0, OX1, OY0, OY1, Z_BACK, SEAM, R_OUT)
    part += rbox(IX0 - LIP_T, IX1 + LIP_T, IY0 - LIP_T, IY1 + LIP_T, SEAM - 0.01, SEAM + LIP_H,
                 R_IN + LIP_T)
    part -= rbox(IX0, IX1, IY0, IY1, Z_BACK_IN, SEAM + LIP_H + 1, R_IN)
    # screw bosses up to the standoff ends
    cb_depth = (BOSS_TOP - Z_BACK) - (SCREW_LEN - SCREW_ENGAGE)
    for x, y in TAB_XY:
        part += cyl_z(x, y, BOSS_D / 2, Z_BACK_IN - 0.01, BOSS_TOP)
        part -= cyl_z(x, y, SCREW_HOLE_D / 2, Z_BACK - 1, BOSS_TOP + 1)
        if cb_depth > 0:
            part -= cyl_z(x, y, HEAD_D / 2, Z_BACK - 1, Z_BACK + cb_depth)
    # vents: two rows of vertical slots
    for yc in (42.0, -36.0):
        x = -48.0
        while x <= 48.0:
            part -= Pos(x, yc, Z_BACK + BACK_T / 2) * extrude(
                Pos(0, 0, -BACK_T) * RectangleRounded(2.6, 14.0, 1.29), amount=2 * BACK_T)
            x += 6.0
    # cable notch: the hole plus a slot through the lip, open toward the bezel
    part -= cable_hole()
    part -= box(OX0 - 1, IX0 + 1, CABLE_Y - CABLE_HOLE_D / 2, CABLE_Y + CABLE_HOLE_D / 2,
                CABLE_Z, SEAM + LIP_H + 1)
    return part


def make_stand() -> Part:
    """Cradle profile in the YZ plane (u = forward, v = up), extruded along x."""
    th = math.radians(TILT)
    c, t = STAND_CLR, STAND_T
    zf, zb = Z_FRONT + c, Z_BACK - c

    def uv(z, y, v0):
        dz, dy = z - Z_FRONT, y - OY0
        return (dz * math.cos(th) - dy * math.sin(th), v0 + dz * math.sin(th) + dy * math.cos(th))

    # lowest point of the cradle sits just inside the base plate
    v0 = 0.0
    v0 = STAND_BASE_T - 0.5 - uv(zb - t, OY0 - c - t, 0.0)[1]
    P = lambda z, y: uv(z, y, v0)  # noqa: E731

    cradle = [
        P(zf, OY0 + STAND_LIP), P(zf, OY0 - c), P(zb, OY0 - c), P(zb, OY0 + STAND_BACK),
        P(zb - t, OY0 + STAND_BACK), P(zb - t, OY0 - c - t), P(zf + t, OY0 - c - t),
        P(zf + t, OY0 + STAND_LIP),
    ]
    u_front = P(zf + t, OY0 - c - t)[0] + 2.0
    u_back = u_front - STAND_DEPTH
    ob, of = P(zb - t, OY0 - c - t), P(zf + t, OY0 - c - t)
    filler = [ob, of, (of[0], 0.5), (ob[0], 0.5)]
    top = P(zb - t, OY0 + STAND_BACK - 2)
    low = P(zb - t, OY0 + STAND_BACK - 14)
    strut = [top, (u_back, STAND_BASE_T - 0.5), (u_back + 10, STAND_BASE_T - 0.5), low]
    base = [(u_back, 0), (u_front, 0), (u_front, STAND_BASE_T), (u_back, STAND_BASE_T)]

    def ext(pts):
        # explicit dir: the face normal follows the polygon winding, which differs per polygon
        face = Plane.YZ * Polygon(*pts, align=None)
        return Pos(-STAND_W / 2, 0, 0) * extrude(face, amount=STAND_W, dir=(1, 0, 0))

    part = ext(base) + ext(filler) + ext(cradle) + ext(strut)
    # open the middle of the back rest and strut above the seat
    seat_top = P(zb, OY0 - c)[1]
    part -= box(-STAND_WINDOW / 2, STAND_WINDOW / 2, u_back - 5, P(zb, 0)[0] + 0.5,
                seat_top + 8.0, 300)
    return part


def case_pose_for_stand() -> tuple:
    """(rotation about x in deg, translation) placing the case in the stand frame, for previews."""
    th = math.radians(TILT)
    v0 = STAND_BASE_T - 0.5 - (((Z_BACK - STAND_CLR - STAND_T) - Z_FRONT) * math.sin(th)
                               + ((OY0 - STAND_CLR - STAND_T) - OY0) * math.cos(th))
    return th, v0


def load_board():
    b = import_step(BOARD_STEP)
    return Pos(*STEP_SHIFT) * b.rotate(Axis.X, 90)


def check(parts: dict, board) -> int:
    bb = board.bounding_box()
    print(f"board bbox x[{bb.min.X:.2f},{bb.max.X:.2f}] y[{bb.min.Y:.2f},{bb.max.Y:.2f}] "
          f"z[{bb.min.Z:.2f},{bb.max.Z:.2f}]")
    bad = 0
    for name, part in parts.items():
        if name == "stand":
            continue
        pb = part.bounding_box()
        vol = 0.0
        hits = []
        # the STEP has no cover glass, so add it (thickness assumed)
        glass = rbox(-GLASS_W / 2, GLASS_W / 2, GLASS_DY - GLASS_H / 2, GLASS_DY + GLASS_H / 2, 0, GLASS_T, 7.0)
        for i, s in enumerate([*board.solids(), *glass.solids()]):
            sb = s.bounding_box()
            if (sb.max.X < pb.min.X or sb.min.X > pb.max.X or sb.max.Y < pb.min.Y
                    or sb.min.Y > pb.max.Y or sb.max.Z < pb.min.Z or sb.min.Z > pb.max.Z):
                continue
            try:
                v = (s & part).volume
            except Exception:  # noqa: BLE001
                continue
            if v > 1e-3:
                vol += v
                hits.append((i, round(v, 3)))
        print(f"{name}: overlap with board {vol:.3f} mm^3 {hits[:10]}")
        bad += vol > 0.01
    return bad


def render(parts: dict, path_prefix: str) -> None:
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from mpl_toolkits.mplot3d.art3d import Poly3DCollection

    def mesh(ax, part, color, alpha=1.0, offset=(0, 0, 0)):
        verts, tris = part.tessellate(0.2, 0.3)
        v = [(p.X + offset[0], p.Y + offset[1], p.Z + offset[2]) for p in verts]
        polys = [[v[a], v[b], v[c]] for a, b, c in tris]
        pc = Poly3DCollection(polys, facecolor=color, edgecolor="none", alpha=alpha)
        pc.set_facecolor(color)
        ax.add_collection3d(pc)
        return v

    views = {
        "front": (20, -60), "back": (20, 120), "left": (10, -150),
    }
    for vname, (el, az) in views.items():
        fig = plt.figure(figsize=(12, 9))
        ax = fig.add_subplot(projection="3d")
        allv = []
        allv += mesh(ax, parts["back"], "#4a6fa5", offset=(0, 0, -25))
        allv += mesh(ax, parts["bezel"], "#d9d9d9", offset=(0, 0, 15))
        xs, ys, zs = zip(*allv)
        ax.set_box_aspect((max(xs) - min(xs), max(ys) - min(ys), max(zs) - min(zs)))
        ax.set_xlim(min(xs), max(xs)); ax.set_ylim(min(ys), max(ys)); ax.set_zlim(min(zs), max(zs))
        ax.view_init(elev=el, azim=az, vertical_axis="y")
        ax.set_axis_off()
        fig.savefig(f"{path_prefix}_case_{vname}.png", dpi=90, bbox_inches="tight")
        plt.close(fig)
    # stand with the case in it
    fig = plt.figure(figsize=(12, 9))
    ax = fig.add_subplot(projection="3d")
    th, v0 = case_pose_for_stand()
    closed = parts["back"] + parts["bezel"]
    # case frame -> stand frame: anchor bottom-front corner, tilt back, then map (z,y)->(u,v)
    placed = (Pos(0, 0, v0) * Rot(math.degrees(-th), 0, 0) * Rot(90, 0, 0)
              * Pos(0, -OY0, -Z_FRONT) * closed)
    allv = mesh(ax, parts["stand"], "#8a6d3b") + mesh(ax, placed, "#4a6fa5", alpha=0.9)
    xs, ys, zs = zip(*allv)
    ax.set_box_aspect((max(xs) - min(xs), max(ys) - min(ys), max(zs) - min(zs)))
    ax.set_xlim(min(xs), max(xs)); ax.set_ylim(min(ys), max(ys)); ax.set_zlim(min(zs), max(zs))
    ax.view_init(elev=15, azim=-130)
    ax.set_axis_off()
    fig.savefig(f"{path_prefix}_stand.png", dpi=90, bbox_inches="tight")
    plt.close(fig)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--preview", action="store_true")
    args = ap.parse_args()
    os.makedirs(OUT, exist_ok=True)

    parts = {"bezel": make_bezel(), "back": make_back(), "stand": make_stand()}
    for name, p in parts.items():
        if not p.is_valid:
            print(f"WARNING: {name} is not a valid solid", file=sys.stderr)
        export_stl(p, os.path.join(OUT, f"{name}.stl"))
        export_step(p, os.path.join(OUT, f"{name}.step"))
        bb = p.bounding_box()
        print(f"{name}: {bb.size.X:.1f} x {bb.size.Y:.1f} x {bb.size.Z:.1f} mm, "
              f"{p.volume / 1000:.1f} cm^3 (~{p.volume / 1000 * 1.24:.0f} g PLA solid)")
    print(f"case outside: {OX1 - OX0:.1f} x {OY1 - OY0:.1f} x {Z_FRONT - Z_BACK:.1f} mm; "
          f"plug end at x={plug_end_x:.1f}, inside of left wall x={IX0:.1f}, walls {WALL:.2f}; "
          f"screw counterbore {(BOSS_TOP - Z_BACK) - (SCREW_LEN - SCREW_ENGAGE):.1f} mm")
    rc = 0
    if args.check:
        rc = check(parts, load_board())
    if args.preview:
        render(parts, os.path.join(OUT, "preview"))
    return rc


if __name__ == "__main__":
    sys.exit(main())
