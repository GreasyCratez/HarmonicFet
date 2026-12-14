"""bent_spec.py - HarmonicFet's BENT page: what goes on the gold board (drawn by tools/bent_board.py).

The board is the harmonic generator itself: Q1 (the JFET that makes the 2nd harmonic), the zener pair D3/D4 (the 3rd),
U1 (the mix amp) and the supply. The bends:
  GATE BIAS  a pot that drags Q1's gate bias towards pinch-off  -> gated, sputtering dying-battery fuzz
  RECTIFY    a diode bridge tacked in front of the generators   -> the octave above, then its harmonics
  RING       a jumper from Q1's drain to the zener pair         -> the 2nd generator ring-modulates the 3rd
  REGEN      a bodge wire from U1's output back to Q1's input   -> a bounded feedback squeal
  BODY       two brass contacts on Q1's gate                    -> hum, hiss, crackle and a wobbling bias
  BLOOM      the coupling cap swapped (down: tiny, up: huge)    -> thin and nasal .. lows that choke and swell
  RAIL       18 V / 9 V / a starved supply                      -> less headroom, then sag and sputter
  BEND       the toggle that switches all of it in (down = the stock unit, bit for bit)

tools/bent_board.py is an unmodified copy of MoodRing's master. This file adds what the master does not have yet:
a gold solder mask (bb.MASKS["gold"]) and the tuning-fork mascot (a wrapper around bb.mascot_mask that draws
"fork" and hands every other kind to the original). Both could be folded into the master copy later.
"""
import math

from PIL import ImageDraw

import bent_board as bb

# ---- the gold solder mask (Twin Harmonic's own colour, 2026-12-05), dark enough that the white silkscreen stays readable ----------------
bb.MASKS["gold"] = dict(sub=(56, 36, 6), pour=(156, 108, 28), hi=(176, 124, 36), hi2=(206, 156, 60),
                       hatch=(196, 146, 52), panel=(28, 19, 5), line=(248, 234, 204),
                       dim=(238, 218, 176), edge=(34, 22, 4), bevel=(162, 120, 40))

# ---- the tuning-fork mascot -------------------------------------------------------------------------------------
_original_mascot = bb.mascot_mask


def _fork_mask(x, y, s):
    """A tuning fork: two tines, the U, the stem and its ball; vibration arcs off the tines in gold."""
    from PIL import Image
    m = Image.new("L", (bb.W * bb.K, bb.H * bb.K), 0)
    d = ImageDraw.Draw(m)
    extras, dots = [], []

    def T(px, py):
        return (x + px * s, y + py * s)

    def rrect(x0, y0, x1, y1, r, fill=255):
        (ax, ay), (bx, by) = T(x0, y0), T(x1, y1)
        d.rounded_rectangle([bb.P(ax), bb.P(ay), bb.P(bx), bb.P(by)], radius=bb.P(r * s), fill=fill)

    def ell(cx, cy, rx, ry, fill=255):
        (ax, ay) = T(cx, cy)
        bb._ell(d, ax, ay, rx * s, ry * s, fill)

    rrect(0, 0, 20, 176, 9)                 # left tine
    rrect(48, 0, 68, 176, 9)                # right tine
    ell(34, 172, 34, 34)                    # the U ...
    rrect(20, -4, 48, 172, 0, 0)            # ... with the gap between the tines cut out
    ell(34, 172, 14, 14, 0)
    rrect(26, 196, 42, 300, 6)              # stem
    ell(34, 304, 12, 12)                    # ball
    rrect(28, 214, 40, 222, 2, 0)           # a knurl ring on the stem
    # it rings: two arcs off each tine tip, and the 2nd / 3rd overtone dots
    for k, off in enumerate((16, 32)):
        h = 34 + 16 * k
        extras.append((bb.bezier(T(-off, 18), T(-off - 10, 18 + h * 0.4), T(-off - 10, 18 + h * 0.8), T(-off, 18 + h), 24), 2.4))
        extras.append((bb.bezier(T(68 + off, 18), T(78 + off, 18 + h * 0.4), T(78 + off, 18 + h * 0.8), T(68 + off, 18 + h), 24), 2.4))
    for k in range(3):
        dots.append((T(34, 40 + 26 * k)[0], T(34, 40 + 26 * k)[1], 3.2 - 0.5 * k))
    return m, extras, dots


def mascot_mask(kind, x, y, s=1.0):
    if kind == "fork":
        return _fork_mask(x, y, s)
    return _original_mascot(kind, x, y, s)


bb.mascot_mask = mascot_mask        # render_board looks it up at call time

# ---- parts ------------------------------------------------------------------------------------------------------
Q1 = (300, 268)          # the JFET (2ND)
BR = (512, 262)          # the bridge rectifier (RECTIFY), centre of the diamond
ZD = (770, 262)          # the zener pair (3RD)
U1 = (930, 340)          # the mix amp
C3 = (500, 400)          # the coupling cap (BLOOM)
SUP = (770, 412)         # the supply (RAIL)
BODY = (214, 422)        # the body contacts (BODY)
MIXY = Q1[1] + 62        # the 2ND's path to U1


def to92(d, x, y, label, sub=""):
    """A TO-92 transistor from above: flat face down, three legs."""
    P, PW = bb.P, bb.PW
    for k in (-1, 0, 1):
        bb.leads(d, (x + k * 8, y + 6), (x + k * 12, y + 26), 2.2)
        bb.solder_joint(d, x + k * 12, y + 26, 3.8)
    d.chord([P(x - 17), P(y - 17), P(x + 17), P(y + 17)], 180, 360, fill=(24, 24, 26), outline=(70, 70, 74), width=PW(1))
    d.rectangle([P(x - 17), P(y - 1), P(x + 17), P(y + 8)], fill=(24, 24, 26), outline=(70, 70, 74), width=PW(1))
    d.arc([P(x - 14), P(y - 14), P(x + 14), P(y + 14)], 200, 260, fill=(90, 90, 96), width=PW(1.6))
    bb.silk_text(d, (x, y - 30), label, 14, anchor="mm")
    if sub:
        bb.silk_text(d, (x, y + 44), sub, 12, anchor="mm")


def bridge(d, cx, cy, r=46):
    """Four signal diodes as a diamond: a full-wave bridge."""
    corners = [(cx, cy - r), (cx + r, cy), (cx, cy + r), (cx - r, cy)]
    for k in range(4):
        a, b = corners[k], corners[(k + 1) % 4]
        mx, my = (a[0] + b[0]) / 2, (a[1] + b[1]) / 2
        ang = math.degrees(math.atan2(b[1] - a[1], b[0] - a[0]))
        bb.leads(d, a, b, 2.0)
        _diode(d, mx, my, ang)
    for x, y in corners:
        bb.solder_joint(d, x, y, 4.5)


def _diode(d, cx, cy, ang, length=26, height=11, body=(214, 120, 60), band=(30, 24, 20)):
    """A glass signal diode at an angle (the bridge needs diagonals)."""
    P = bb.P
    a = math.radians(ang)
    ux, uy = math.cos(a), math.sin(a)
    vx, vy = -uy, ux
    hl, hh = length / 2, height / 2
    poly = [(cx - ux * hl - vx * hh, cy - uy * hl - vy * hh), (cx + ux * hl - vx * hh, cy + uy * hl - vy * hh),
            (cx + ux * hl + vx * hh, cy + uy * hl + vy * hh), (cx - ux * hl + vx * hh, cy - uy * hl + vy * hh)]
    d.polygon(bb.pts(poly), fill=body, outline=tuple(int(c * 0.55) for c in body))
    bx = cx + ux * (hl - 6)
    by = cy + uy * (hl - 6)
    band_poly = [(bx - ux * 2.5 - vx * hh, by - uy * 2.5 - vy * hh), (bx + ux * 2.5 - vx * hh, by + uy * 2.5 - vy * hh),
                 (bx + ux * 2.5 + vx * hh, by + uy * 2.5 + vy * hh), (bx - ux * 2.5 + vx * hh, by - uy * 2.5 + vy * hh)]
    d.polygon(bb.pts(band_poly), fill=band)
    d.line([(P(cx - ux * (hl - 4) - vx * (hh - 3)), P(cy - uy * (hl - 4) - vy * (hh - 3))),
            (P(cx + ux * (hl - 9) - vx * (hh - 3)), P(cy + uy * (hl - 9) - vy * (hh - 3)))], fill=(250, 200, 150), width=bb.PW(1.4))


def parts(d, lyr):
    _ = lyr
    # Q1: the FET and its bias network
    to92(d, Q1[0], Q1[1], "Q1", "J-FET")
    bb.resistor(d, Q1[0] - 104, Q1[0] - 40, Q1[1] + 2)
    bb.silk_text(d, (Q1[0] - 72, Q1[1] - 20), "R2 1M", 12, anchor="mm")
    bb.pot(d, 162, 234, 24, "BIAS")
    bb.ceramic(d, Q1[0] + 104, Q1[1] - 26, 10, "47p")
    # the bridge rectifier, tacked on
    bridge(d, BR[0], BR[1])
    bb.silk_text(d, (BR[0] + 64, BR[1] - 46), "BR1", 13, anchor="mm")
    # the zener pair (3RD) and its resistor
    bb.glass_diode(d, ZD[0], ZD[1] - 18, (214, 104, 40), (24, 20, 18))
    bb.glass_diode(d, ZD[0], ZD[1] + 18, (214, 104, 40), (24, 20, 18))
    bb.silk_text(d, (ZD[0] - 40, ZD[1] + 30), "D3 D4  5V1", 12)      # below the pair: the RING clip lands above
    bb.resistor(d, ZD[0] + 34, ZD[0] + 104, ZD[1])
    # U1: the mix amp
    bb.dip(d, U1[0], U1[1], 8, 78, 48, ["TL072"], print_size=13)
    bb.silk_text(d, (U1[0] - 50, U1[1] + 46), "U1", 13)
    bb.film_box(d, U1[0] + 2, U1[1] - 78, 46, 20, "100n")
    # the coupling cap (BLOOM) and the supply (RAIL)
    bb.electrolytic(d, C3[0] - 40, C3[1], 15, "C3 1u")
    bb.trimpot(d, SUP[0] - 64, SUP[1] - 6, 24, 30)
    bb.silk_text(d, (SUP[0] - 64, SUP[1] - 30), "VR2", 12, anchor="mm")
    bb.electrolytic(d, SUP[0] + 6, SUP[1] - 6, 17, "C9 100u")
    bb.glass_diode(d, SUP[0] + 96, SUP[1] - 6, (220, 220, 224), (24, 24, 28), length=30, height=12)
    bb.silk_text(d, (SUP[0] + 80, SUP[1] + 16), "18V IN", 12)
    # BODY: two brass contacts on Q1's gate
    for x in (BODY[0] - 18, BODY[0] + 18):
        bb.body_contact(d, x, BODY[1])


def on_tape(d, lyr):
    _ = lyr
    # BLOOM: the swapped coupling cap, a fat can taped down next to the stock one
    bb.electrolytic(d, C3[0] + 34, C3[1] - 2, 22, "")
    bb.leads(d, (C3[0] - 40 + 16, C3[1]), (C3[0] + 34 - 22, C3[1] - 2), 2.2)


PRODUCT = "HarmonicFet"
TABS = ["MAIN", "BENT"]
ACTIVE = 1
DEMO = {"Gate Bias": (0.55, "55 %"), "Rectify": (0.30, "30 %"), "Ring": (0.0, "0 %"), "Regen": (0.20, "20 %"),
        "Body": (0.40, "40 %"), "Bloom": (0.70, "Bloom 40"), "Rail": (2, ""), "Bend": (1, "")}

SPEC = dict(
    mask="gold",
    title="HARMONICFET",
    rev="REV GC-27",
    mascot=("fork", 1166, 168, 0.80),
    seed=8,
    top=[
        dict(kind="knob", param="Gate Bias", name="Gate Bias", to=(162, 208)),
        dict(kind="knob", param="Rectify", name="Rectify", to=(BR[0] - 30, BR[1] - 46)),
        dict(kind="knob", param="Ring", name="Ring", to=(ZD[0] + 32, ZD[1] - 40)),
        dict(kind="knob", param="Regen", name="Regen", to=(1000, 300), pad_dx=120),
    ],
    bottom=[
        dict(kind="knob", param="Body", name="Body", to=(BODY[0], BODY[1] + 16)),
        dict(kind="knob", param="Bloom", name="Bloom", to=(C3[0] - 40, C3[1] + 30)),
        dict(kind="seg", param="Rail", name="Rail", options=["18V", "9V", "STARVE"], to=(SUP[0] + 6, SUP[1] + 30)),
        dict(kind="toggle", param="Bend", name="BEND"),
    ],
    traces=[
        [(Q1[0] + 12, Q1[1] + 26), (Q1[0] + 12, MIXY - 20), (Q1[0] + 32, MIXY), (BR[0] - 60, MIXY)],             # Q1 -> mix
        [(Q1[0] + 24, Q1[1] - 2), (BR[0] - 46, Q1[1] - 2), (BR[0] - 46, BR[1])],                                     # input -> bridge
        [(BR[0] + 46, BR[1]), (ZD[0] - 46, BR[1]), (ZD[0] - 30, ZD[1] - 18)],                                        # bridge -> zeners
        [(ZD[0] + 104, ZD[1]), (U1[0] - 30, ZD[1]), (U1[0] - 30, U1[1] - 36)],                                       # zeners -> U1
        [(BR[0] - 60, MIXY), (U1[0] - 70, MIXY), (U1[0] - 50, U1[1] - 10)],                                         # Q1 mix -> U1
        [(SUP[0] + 116, SUP[1] - 6), (U1[0] + 40, SUP[1] - 6), (U1[0] + 40, U1[1] + 36)],                            # supply -> U1
    ],
    parts=parts,
    tape=[(C3[0] + 30, C3[1] - 2, 90, 34, -4, 41)],
    on_tape=on_tape,
    wires=[
        ((162, 258), (190, 300), (238, 300), (Q1[0] - 12, Q1[1] + 22), (240, 200, 40)),                  # BIAS pot -> Q1 gate
        ((1000, 300), (1030, 170), (420, 150), (Q1[0] - 20, Q1[1] - 6), (60, 160, 236)),                # REGEN: U1 out -> Q1 in
    ],
    leads=[((Q1[0] + 12, Q1[1] + 22), (ZD[0] + 20, ZD[1] - 30), -50, -130, (220, 40, 40), 70)],         # RING: drain -> zeners
    glue=[(BODY[0], BODY[1] - 14, 26, 14)],
    kapton=[(BR[0] - 46, BR[1] + 4, 30, 14, 30, 22)],
    sticker=(642, 404),
    notes=[
        (40, 170, "starve", 20, -4),
        (40, 192, "the gate", 20, -4),
        (566, 292, "octave up", 19, -3),
        (640, 196, "ring it", 19, 3),
        (1000, 350, "squeal!", 20, -4),
        (252, 438, "finger here", 19, -3),
        (420, 446, "bigger cap", 19, 3),
        (860, 446, "kill the rail", 19, -2),
        (1120, 448, "flip it", 20, -5),
    ],
    arrows=[[(84, 214), (110, 226), (136, 232)]],
    skulls=[(1052, 200, 10)],
    stars=[(118, 186), (1244, 446)],
    tag=(1004, 430),
    legend=(72, 344),  mark_w=90,
)

