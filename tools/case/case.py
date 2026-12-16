"""Parametric 3D-printable enclosure + desk stand for the Waveshare ESP32-S3-Touch-LCD-7.

Three parts (STL + STEP in out/):
  bezel.stl  front frame. Print face down (window chamfer on the bed side is fine at 45 deg).
  back.stl   back shell. Screws to the board's four 8 mm F-F standoffs (M3). Print back face down.
  stand.stl  desk cradle the closed case leans into (15 deg). Print base down. No supports.

The USB-C cable exits the LEFT side through a round hole split by the bezel/back seam: plug the
cable into the board, lay it in the back shell's notch, then snap the bezel on.

Run (from this folder):
  .venv\\Scripts\\python case.py             build parts -> out/
  .venv\\Scripts\\python case.py --check     also load the board STEP and report collisions
  .venv\\Scripts\\python case.py --preview   also render PNG previews -> out/

Coordinates: front view with the UI upright. x right, y up, z toward the viewer. Origin is the
centre of the panel's 165.4 x 97.6 outline, z = 0 at the front of the glass. All sizes in mm.
"""

import argparse
import math
import os
import sys

from build123d import (
    Axis, Box, Cylinder, Part, Plane, Polygon, Pos, Rectangle, RectangleRounded, Rot,
    export_step, export_stl, extrude, import_step,
)

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "out")
BOARD_STEP = os.environ.get(
    "BOARD_STEP",
    r"D:\src\Electronics\ESP32-S3-Touch-LCD-7\hardware\dimensions\ESP32-S3-LCD-7.stp",
)

# ---------------------------------------------------------------- board (Waveshare STEP + drawing)
BOARD_X = (-82.70, 82.70)      # metal frame, 165.4
BOARD_Y = (-49.42, 49.30)      # 97.6 frame plus small protrusions at the top and bottom edges
GLASS_LEFT_X = -82.0           # cover glass is 164.0 wide
BOARD_BACK_Z = -16.2           # tallest parts (JST headers) behind the front of the glass
VIEW_X = (-76.6, 79.9)         # visible area 156.5 x 88.82 (black mask edge)
VIEW_Y = (-46.9, 41.92)
TAB_XY = [(-63.26, 35.16), (62.94, 35.16), (-63.26, -30.49), (62.94, -30.49)]  # M3 PEM nuts
TAB_BACK_Z = -6.3              # back face of the tab the standoff sits on
STANDOFF = 8.0                 # supplied F-F standoffs

# STEP -> case frame: rotate +90 deg about X, then shift (checked against the drawing).
STEP_SHIFT = (-1.65, 2.38, 1.40)

# ---------------------------------------------------------------- cable (measured on hardware)
PORT_FROM_LEFT = 40.0          # UART1 socket face -> left edge of the glass. STEP model says ~26!
PLUG_LEN = 30.0                # plug incl. strain relief
CABLE_D = 5.0
CABLE_HOLE_D = 6.5
CABLE_Y = 2.0                  # cable centre height (plug bottom 45 mm above the glass bottom)
CABLE_Z = -9.7                 # cable centre depth = the seam

# ---------------------------------------------------------------- case
CLR = 0.5                      # board to inner wall
WALL = 2.8
R_OUT = 3.0                    # outer corner radius (xy)
FRONT_T = 2.0                  # bezel plate over the glass
FRONT_GAP = 0.2                # glass to bezel plate (board is held by the back shell screws)
BACK_T = 2.4
BACK_CLR = 1.0                 # tallest part to inner back wall
SEAM = CABLE_Z
LIP_H = 4.0                    # back-shell lip that slides inside the bezel
LIP_T = 1.1
FIT = 0.2                      # lip to bezel gap (total)
SNAP_R = 0.5                   # snap bump radius on the lip (groove is +0.1)
SNAP_LEN = 36.0
SNAP_X = (-45.0, 45.0)

SCREW_LEN = 6.0                # M3 screw into the standoff
SCREW_ENGAGE = 3.0             # thread length wanted inside the standoff
BOSS_D = 8.0
SCREW_HOLE_D = 3.4
HEAD_D = 6.2                   # counterbore for an M3 cap/pan head

# ---------------------------------------------------------------- stand
TILT = 15.0                    # degrees back from vertical
STAND_W = 120.0
STAND_T = 3.0                  # cradle wall
STAND_CLR = 0.4
STAND_LIP = 4.0                # front lip height (must stay below the visible area)
STAND_BACK = 65.0              # back rest height along the case back
STAND_BASE_T = 4.0
STAND_DEPTH = 110.0            # front-to-back footprint
STAND_WINDOW = 80.0            # open middle of the back rest (vents, less plastic)

# ---------------------------------------------------------------- derived
plug_end_x = GLASS_LEFT_X + PORT_FROM_LEFT - PLUG_LEN
IX0 = min(BOARD_X[0] - CLR, plug_end_x - 1.0)   # grows left if the plug needs the room
IX1 = BOARD_X[1] + CLR
IY0 = BOARD_Y[0] - CLR
IY1 = BOARD_Y[1] + CLR
OX0, OX1, OY0, OY1 = IX0 - WALL, IX1 + WALL, IY0 - WALL, IY1 + WALL
Z_FRONT_IN = FRONT_GAP
Z_FRONT = Z_FRONT_IN + FRONT_T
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


def snap_bumps(r, extra_len=0.0) -> list[Part]:
    """Half-round ridges along x on the top and bottom lip faces."""
    out = []
    z = SEAM + LIP_H / 2
    for x in SNAP_X:
        for y in (IY1 + LIP_T, IY0 - LIP_T):
            out.append(Pos(x, y, z) * Rot(0, 90, 0) * Cylinder(r, SNAP_LEN + extra_len))
    return out


def make_bezel() -> Part:
    part = rbox(OX0, OX1, OY0, OY1, SEAM, Z_FRONT, R_OUT)
    part -= box(IX0, IX1, IY0, IY1, SEAM - 1, Z_FRONT_IN)
    # rabbet for the back shell lip
    g = LIP_T + FIT
    part -= box(IX0 - g, IX1 + g, IY0 - g, IY1 + g, SEAM - 1, SEAM + LIP_H + FIT)
    # window: straight part plus a 45 deg chamfer on the front edge
    m = 0.5
    vx0, vx1, vy0, vy1 = VIEW_X[0] - m, VIEW_X[1] + m, VIEW_Y[0] - m, VIEW_Y[1] + m
    part -= box(vx0, vx1, vy0, vy1, Z_FRONT_IN - 1, Z_FRONT + 1)
    ch = 1.2
    sk = Rectangle(vx1 - vx0, vy1 - vy0)
    part -= Pos((vx0 + vx1) / 2, (vy0 + vy1) / 2, Z_FRONT - ch) * extrude(sk, amount=ch + 0.01, taper=-45)
    part -= Pos((vx0 + vx1) / 2, (vy0 + vy1) / 2, Z_FRONT) * extrude(
        Rectangle(vx1 - vx0 + 2 * ch, vy1 - vy0 + 2 * ch), amount=1)
    for b in snap_bumps(SNAP_R + 0.1, extra_len=2.0):
        part -= b
    part -= cable_hole()
    return part


def make_back() -> Part:
    part = rbox(OX0, OX1, OY0, OY1, Z_BACK, SEAM, R_OUT)
    part -= box(IX0, IX1, IY0, IY1, Z_BACK_IN, SEAM + 1)
    lip = box(IX0 - LIP_T, IX1 + LIP_T, IY0 - LIP_T, IY1 + LIP_T, SEAM - 0.01, SEAM + LIP_H)
    lip -= box(IX0, IX1, IY0, IY1, SEAM - 1, SEAM + LIP_H + 1)
    part += lip
    for b in snap_bumps(SNAP_R):
        part += b
    # screw bosses up to the standoff ends
    cb_depth = (BOSS_TOP - Z_BACK) - (SCREW_LEN - SCREW_ENGAGE)
    for x, y in TAB_XY:
        part += cyl_z(x, y, BOSS_D / 2, Z_BACK_IN - 0.01, BOSS_TOP)
        part -= cyl_z(x, y, SCREW_HOLE_D / 2, Z_BACK - 1, BOSS_TOP + 1)
        if cb_depth > 0:
            part -= cyl_z(x, y, HEAD_D / 2, Z_BACK - 1, Z_BACK + cb_depth)
    # vents: two rows of vertical slots
    for yc in (37.0, -38.0):
        x = -48.0
        while x <= 48.0:
            part -= Pos(x, yc, Z_BACK + BACK_T / 2) * extrude(
                Pos(0, 0, -BACK_T) * RectangleRounded(2.6, 14.0, 1.29), amount=2 * BACK_T)
            x += 6.0
    # cable notch: the hole plus everything above it through the lip, open toward the bezel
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
        for i, s in enumerate(board.solids()):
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
          f"plug end at x={plug_end_x:.1f}, inner left wall x={IX0:.1f}; "
          f"screw counterbore {(BOSS_TOP - Z_BACK) - (SCREW_LEN - SCREW_ENGAGE):.1f} mm")
    rc = 0
    if args.check:
        rc = check(parts, load_board())
    if args.preview:
        render(parts, os.path.join(OUT, "preview"))
    return rc


if __name__ == "__main__":
    sys.exit(main())
