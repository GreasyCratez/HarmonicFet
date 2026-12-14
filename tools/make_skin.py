#!/usr/bin/env python3
"""HarmonicFet skin: writes Plugin Skins (TUI.json, Q-Links.json, every PNG) from code, plus screen previews.

Two tabs (function keys):
  MAIN  the rack unit. Modelled on the two-section FET / zener harmonics rack unit it imitates: a golden-orange
        faceplate with rack ears, thin dark rounded section outlines with title-case names, black beaked knobs in
        dotted scale rings, chrome bat toggles with jewel caps, rotary selectors with their positions printed round
        them. Three sections, one per row, and every row is one Q-Link bank (RowTopDown):
          2nd Harmonic   Drive  Level  Shape  Focus      (In toggle + LED on the left, Works On toggle on the right)
          3rd Harmonic   Drive  Level  Shape  Focus      (the same)
          master         Input  Mix    Output Listen To  (badge on the left; Path, Stereo, Quality toggles on the right)
        Switches are touch controls outside the Q-Link frames (they stay plugin parameters).
  BENT  the circuit-bent board, drawn by tools/bent_board.py (unmodified master copy) from tools/bent_spec.py.

No native MenuOverlay anywhere (it is blank on the MPC for third-party plugins): every choice is either a rotary
selector whose positions are tappable legends, or a toggle whose legends are tappable.

One layout table (main_widgets) drives the TUI.json and the preview renders, so the previews show exactly the geometry
the MPC gets (the value text is approximate: the MPC draws it in Titillium Web). Fonts: only the OFL fonts in
tools/fonts (Barlow Semi Condensed, Sedgwick Ave) are baked into the PNGs.

Usage:  make_skin.py <build/params.json> <out skins dir> [--preview <dir>]
"""
import argparse
import json
import math
import os
import shutil
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.environ.get("MPC_SDK") or os.path.join(HERE, "..", "..", ".."), "tools"))
from gen_ui import (Obj, obj, dump_json, entry, component_definition, action, knob_filmstrip_data,  # noqa: E402
                    button_data, knob_overlay_data, overlay_component)
import bent_board  # noqa: E402  the BENT page, shared look across the GreasyCratez family
import bent_spec   # noqa: E402  (also adds the orange mask and the tuning-fork mascot to bent_board)

FONT_SEMI = os.path.join(HERE, "fonts", "BarlowSemiCondensed-SemiBold.ttf")
FONT_MED = os.path.join(HERE, "fonts", "BarlowSemiCondensed-Medium.ttf")

# ------------------------------------------------------------------------------------------------------------------
# Parameters: a mirror of src/HarmonicFet.cpp (checked against build/params.json)
# ------------------------------------------------------------------------------------------------------------------
PARAMS = ["Output", "Input", "Mix",
          "2nd Harmonic", "2nd Drive", "2nd Level", "2nd Shape", "2nd Focus", "2nd Works On",
          "3rd Harmonic", "3rd Drive", "3rd Level", "3rd Shape", "3rd Focus", "3rd Works On",
          "Signal Path", "Stereo Mode", "Listen To", "Quality",
          "Gate Bias", "Rectify", "Ring", "Regen", "Body", "Bloom", "Rail", "Bend"]
P = {n: i for i, n in enumerate(PARAMS)}
FOCUS = ["Full", "Low", "Mid", "High"]
WORKS = ["Both", "L / Mid", "R / Side"]
CHOICES = {"2nd Focus": FOCUS, "3rd Focus": FOCUS, "2nd Works On": WORKS, "3rd Works On": WORKS,
           "Signal Path": ["Parallel", "Serial"], "Stereo Mode": ["L / R", "Mid / Side"],
           "Listen To": ["All", "Added", "Mid", "Side"], "Quality": ["Eco", "HQ 2x"], "Rail": ["18V", "9V", "Starve"]}
BOOLS = ["2nd Harmonic", "3rd Harmonic", "Bend"]


def H(name):
    return "Parameter %d" % P[name]


# ------------------------------------------------------------------------------------------------------------------
# Palette (sampled from photos of the hardware) and geometry
# ------------------------------------------------------------------------------------------------------------------
W, HT = 1280, 628
SS = 4                          # supersampling for the small assets
BS = 2                          # supersampling for the backgrounds

PANEL = (244, 170, 44)          # golden-orange anodised faceplate
PANEL_HI = (250, 186, 66)
PANEL_LO = (228, 150, 34)
LINE = (58, 42, 26)             # section outlines
INK = (40, 29, 17)              # printing
INK_SOFT = (92, 64, 30)
PILL = (50, 36, 22)             # value windows
VALUE = (255, 232, 196)
AMBER = (255, 176, 40)
SLOT = (26, 20, 14)

BAND_Y = [12, 221, 430]
BAND_H = 186
BOX_L = (66, 266)
BOX_M = (284, 932)
BOX_R = (950, 1214)
CELL_PITCH = (BOX_M[1] - BOX_M[0]) // 4          # 162
CELL_W = 150
CELL_TOP, CELL_BOT = 10, 176                       # cell extent inside a band (symmetric in the box)
KNOB_CY = 100                                      # knob centre, from the band top
RING_R = 55
KNOB_IMG = 100                                     # knob film strip size
SEL_IMG = 88                                       # rotary selector film strip size
PILL_W, PILL_H, PILL_CY = 80, 24, 160
NAME_CY = 25
QPAD = 8                                           # Q-Link frame: this far outside the knob box
TOG = 72                                           # bat toggle image size
LED = 30
SEL_ANG = [-72.0, -24.0, 24.0, 72.0]               # selector positions, degrees clockwise from 12 o'clock
SWEEP = 250.0                                      # knob travel, degrees
SEL_R = 58                                         # legend radius round a selector


CELL_CX = [368, 522, 676, 838]                     # three knobs, then the rotary selector (it needs more room)
SEL_HALF = 85                                      # the selector cell's half width (legends included)
SEL_CY = 106                                       # the selector's centre, from the band top


def cell_cx(k):
    return CELL_CX[k]


def font(path, size):
    return ImageFont.truetype(path, int(round(size)))


def rgba(rgb, a=255):
    return tuple(rgb) + (a,)


def argb(rgb, a=255):
    return "%02x%02x%02x%02x" % (a, rgb[0], rgb[1], rgb[2])


def mix(c1, c2, t):
    return tuple(int(round(c1[i] + (c2[i] - c1[i]) * t)) for i in range(3))


def down(im, w, h):
    return im.resize((w, h), Image.LANCZOS)


def layer(w, h):
    return Image.new("RGBA", (w, h), (0, 0, 0, 0))


def text_w(fnt, text):
    return ImageDraw.Draw(Image.new("RGBA", (4, 4))).textlength(text, font=fnt)


def blur_shadow(mask_img, radius, alpha, colour=(0, 0, 0)):
    """An RGBA shadow layer from an L mask."""
    sh = Image.new("RGBA", mask_img.size, colour + (0,))
    sh.putalpha(mask_img.point(lambda v: int(v * alpha)))
    return sh.filter(ImageFilter.GaussianBlur(radius))


def disc(size, cx, cy, r):
    m = Image.new("L", (size, size), 0)
    ImageDraw.Draw(m).ellipse([cx - r, cy - r, cx + r, cy + r], fill=255)
    return m


def polar(cx, cy, r, deg):
    """deg clockwise from 12 o'clock."""
    a = math.radians(deg)
    return cx + r * math.sin(a), cy - r * math.cos(a)


# ------------------------------------------------------------------------------------------------------------------
# Hardware pieces
# ------------------------------------------------------------------------------------------------------------------
def spun_top(size, cx, cy, r, base=24, amp=26):
    """A black knob top with a spun (conical) sheen, fixed light from the top left."""
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32)
    th = np.arctan2(yy - cy, xx - cx)
    v = base + amp * (0.55 * np.cos(2 * (th + 2.2)) + 0.45 * np.cos(th + 2.3)) * 0.5 + amp * 0.35
    rr = np.hypot(xx - cx, yy - cy) / r
    v = v + 10 * np.exp(-((rr - 0.25) ** 2) / 0.02) * 0.3
    v = np.clip(v, 6, 120)
    rgb = np.stack([v, v, v * 1.03], -1).astype(np.uint8)
    im = Image.fromarray(rgb).convert("RGBA")
    im.putalpha(disc(size, cx, cy, r))
    return im


def beaked_knob_strip(size, frames, angles=None, sweep=270.0, body=0.34, beak=0.47):
    """The hardware's black knob: a knurled skirt with a beak (pointer fin), a spun top, a white line at the beak tip.
    angles: per-frame pointer angles (degrees clockwise from 12); default = a linear sweep."""
    big = size * SS
    c = big / 2
    rb = big * body
    # the static body (light does not turn with the knob)
    base = layer(big, big)
    m = disc(big, c + big * 0.025, c + big * 0.04, rb * 1.02)
    base.alpha_composite(blur_shadow(m, big * 0.03, 0.55))
    skirt = Image.new("RGBA", (big, big), (16, 16, 18, 255))
    skirt.putalpha(disc(big, c, c, rb))
    base.alpha_composite(skirt)
    d = ImageDraw.Draw(base)
    for k in range(72):                                   # knurled edge
        a = 2 * math.pi * k / 72
        col = (120, 120, 124, 120) if math.cos(a + 2.3) > 0.2 else (70, 70, 74, 90)
        d.line([(c + math.cos(a) * rb * 0.86, c + math.sin(a) * rb * 0.86), (c + math.cos(a) * rb * 0.99, c + math.sin(a) * rb * 0.99)],
               fill=col, width=max(1, SS))
    base.alpha_composite(spun_top(big, c, c, rb * 0.80))
    d = ImageDraw.Draw(base)
    d.ellipse([c - rb * 0.80, c - rb * 0.80, c + rb * 0.80, c + rb * 0.80], outline=(8, 8, 10, 255), width=SS)
    d.arc([c - rb * 0.98, c - rb * 0.98, c + rb * 0.98, c + rb * 0.98], 195, 285, fill=(150, 150, 156, 140), width=SS)

    strip = Image.new("RGBA", (size, size * frames), (0, 0, 0, 0))
    for fi in range(frames):
        ang = angles[fi] if angles else -sweep / 2 + sweep * fi / max(1, frames - 1)
        im = layer(big, big)
        # the beak: a tapered fin under the skirt
        tip = polar(c, c, big * beak, ang)
        l1 = polar(c, c, rb * 0.92, ang - 24)
        l2 = polar(c, c, rb * 0.92, ang + 24)
        fin = layer(big, big)
        ImageDraw.Draw(fin).polygon([l1, tip, l2, (c, c)], fill=(20, 20, 22, 255))
        sh = blur_shadow(fin.getchannel("A"), big * 0.02, 0.5)
        im.alpha_composite(sh, (int(big * 0.02), int(big * 0.035)))
        im.alpha_composite(fin)
        im.alpha_composite(base)
        dd = ImageDraw.Draw(im)
        # the fin's highlight edge and the white line at its tip
        dd.line([polar(c, c, rb * 1.0, ang - 6), polar(c, c, big * beak * 0.96, ang - 1.5)], fill=(90, 90, 96, 200), width=max(1, SS // 2))
        p0, p1 = polar(c, c, rb * 1.02, ang), polar(c, c, big * beak * 0.93, ang)
        dd.line([p0, p1], fill=(250, 250, 246, 255), width=int(SS * 2.0))
        strip.paste(down(im, size, size), (0, fi * size))
    return strip


def chrome_disc(big, cx, cy, r, light=(244, 244, 246), dark=(110, 110, 116), angle=-50):
    yy, xx = np.mgrid[0:big, 0:big].astype(np.float32)
    a = math.radians(angle)
    t = ((xx - cx) * math.cos(a) + (yy - cy) * math.sin(a)) / (2 * r) + 0.5
    t = np.clip(t, 0, 1)
    rgb = np.stack([light[i] + (dark[i] - light[i]) * t for i in range(3)], -1).astype(np.uint8)
    im = Image.fromarray(rgb).convert("RGBA")
    im.putalpha(disc(big, cx, cy, r))
    return im


def jewel(big, cx, cy, r, colour):
    """A glossy jewel cap (sphere)."""
    yy, xx = np.mgrid[0:big, 0:big].astype(np.float32)
    dx, dy = (xx - (cx - r * 0.35)) / r, (yy - (cy - r * 0.4)) / r
    t = np.clip(np.hypot(dx, dy) / 1.5, 0, 1)
    hi = tuple(min(255, int(v * 0.35 + 190)) for v in colour)
    lo = tuple(int(v * 0.35) for v in colour)
    rgb = np.empty((big, big, 3), np.float32)
    for i in range(3):
        rgb[..., i] = np.where(t < 0.35, hi[i] + (colour[i] - hi[i]) * (t / 0.35), colour[i] + (lo[i] - colour[i]) * ((t - 0.35) / 0.65))
    im = Image.fromarray(np.clip(rgb, 0, 255).astype(np.uint8)).convert("RGBA")
    im.putalpha(disc(big, cx, cy, r))
    d = ImageDraw.Draw(im)
    d.ellipse([cx - r * 0.55, cy - r * 0.62, cx - r * 0.05, cy - r * 0.22], fill=(255, 255, 255, 200))
    return im


def bat_toggle(size, direction, colour):
    """A chrome bat toggle with a jewel cap, from the front. direction: 'up', 'down', 'left', 'right'."""
    big = size * SS
    c = big / 2
    im = layer(big, big)
    # washer + hex nut
    m = disc(big, c + big * 0.02, c + big * 0.03, big * 0.25)
    im.alpha_composite(blur_shadow(m, big * 0.025, 0.45))
    im.alpha_composite(chrome_disc(big, c, c, big * 0.25, (236, 236, 238), (120, 120, 126)))
    hexl = layer(big, big)
    ImageDraw.Draw(hexl).polygon([polar(c, c, big * 0.19, 30 + 60 * k) for k in range(6)], fill=(255, 255, 255, 255))
    nut = chrome_disc(big, c, c, big * 0.2, (210, 210, 214), (96, 96, 102), angle=130)
    nut.putalpha(hexl.getchannel("A"))
    im.alpha_composite(nut)
    d = ImageDraw.Draw(im)
    d.polygon([polar(c, c, big * 0.19, 30 + 60 * k) for k in range(6)], outline=(80, 80, 86, 255))
    d.ellipse([c - big * 0.1, c - big * 0.1, c + big * 0.1, c + big * 0.1], fill=(40, 40, 44, 255))
    # the lever: a tapered chrome bat towards the jewel
    vec = {"up": (0, -1), "down": (0, 1), "left": (-1, 0), "right": (1, 0)}[direction]
    tipd = big * 0.29
    tx, ty = c + vec[0] * tipd, c + vec[1] * tipd
    px, py = -vec[1], vec[0]
    lever = layer(big, big)
    ImageDraw.Draw(lever).polygon([(c + px * big * 0.055, c + py * big * 0.055), (tx + px * big * 0.085, ty + py * big * 0.085),
                                   (tx - px * big * 0.085, ty - py * big * 0.085), (c - px * big * 0.055, c - py * big * 0.055)],
                                  fill=(255, 255, 255, 255))
    lev = chrome_disc(big, c, c, big * 0.5, (250, 250, 252), (130, 130, 136), angle=-90 if vec[0] == 0 else 0)
    lev.putalpha(lever.getchannel("A"))
    im.alpha_composite(blur_shadow(lever.getchannel("A"), big * 0.02, 0.5), (int(big * 0.015), int(big * 0.03)))
    im.alpha_composite(lev)
    # the jewel cap
    jr = big * 0.15
    jm = disc(big, tx + big * 0.015, ty + big * 0.03, jr)
    im.alpha_composite(blur_shadow(jm, big * 0.02, 0.5))
    im.alpha_composite(jewel(big, tx, ty, jr, colour))
    return down(im, size, size)


def led_strip(size, colour):
    """Two frames: off, on (lit, with a glow)."""
    big = size * SS
    c = big / 2
    strip = Image.new("RGBA", (size, size * 2), (0, 0, 0, 0))
    for fi in range(2):
        im = layer(big, big)
        if fi:
            glow = disc(big, c, c, big * 0.42)
            g = Image.new("RGBA", (big, big), colour + (0,))
            g.putalpha(glow.point(lambda v: int(v * 0.85)))
            im.alpha_composite(g.filter(ImageFilter.GaussianBlur(big * 0.08)))
        d = ImageDraw.Draw(im)
        d.ellipse([c - big * 0.26, c - big * 0.26, c + big * 0.26, c + big * 0.26], fill=(70, 52, 30, 255))
        body = mix(colour, (255, 236, 170), 0.25) if fi else mix(colour, (60, 50, 40), 0.72)
        im.alpha_composite(jewel(big, c, c, big * 0.2, body))
        strip.paste(down(im, size, size), (0, fi * size))
    return strip


def legend_button(text, on, w, h, size=17):
    """A printed position name; lit = a dark window with amber text."""
    big = layer(w * SS, h * SS)
    d = ImageDraw.Draw(big)
    f = font(FONT_SEMI, size * SS)
    if on:
        d.rounded_rectangle([SS, SS, w * SS - SS, h * SS - SS], radius=(h * SS) // 2 - SS, fill=rgba(PILL))
        d.text((w * SS / 2, h * SS / 2 + SS * 0.5), text, font=f, fill=rgba(AMBER), anchor="mm")
    else:
        d.text((w * SS / 2, h * SS / 2 + SS * 0.5), text, font=f, fill=rgba(INK), anchor="mm")
    return down(big, w, h)


# ------------------------------------------------------------------------------------------------------------------
# Layout table: every live control on MAIN, shared by TUI.json and the previews
# ------------------------------------------------------------------------------------------------------------------
def band_knobs(b):
    if b < 2:
        s = "2nd " if b == 0 else "3rd "
        return [s + "Drive", s + "Level", s + "Shape", s + "Focus"]
    return ["Input", "Mix", "Output", "Listen To"]


KNOB_NAMES = {"Drive": "Drive", "Level": "Level", "Shape": "Shape", "Focus": "Focus", "Input": "Input", "Mix": "Mix",
              "Output": "Output", "Listen To": "Listen To"}
SEL_TEXT = {"Focus": FOCUS, "Listen To": ["All", "Added", "Mid", "Side"]}


def short(p):
    return p[4:] if p[:4] in ("2nd ", "3rd ") else p


def main_widgets():
    wg = []
    for b, y0 in enumerate(BAND_Y):
        for k, p in enumerate(band_knobs(b)):
            cx = cell_cx(k)
            if k < 3:
                wg.append(dict(kind="knob", param=p, cx=cx, cy=y0 + KNOB_CY, y0=y0, strip="knob_beak.png", size=KNOB_IMG, frames=127))
            else:
                cy = y0 + SEL_CY
                wg.append(dict(kind="sel", param=p, cx=cx, cy=cy, y0=y0, strip="knob_sel.png", size=SEL_IMG, frames=4))
                for i, t in enumerate(SEL_TEXT[short(p)]):
                    lx, ly = polar(cx, cy, SEL_R, SEL_ANG[i])
                    w = int(text_w(font(FONT_SEMI, 17), t)) + 20
                    outer = abs(SEL_ANG[i]) > 45
                    lx += (w / 2 - 12) * (1 if SEL_ANG[i] > 0 else -1) if outer else 0
                    ly -= 12 if not outer else 4
                    wg.append(dict(kind="legend", param=p, idx=i, n=4, x=int(lx - w / 2), y=int(ly - 14), w=w, h=28, text=t,
                                   img="lg_%s_%d" % (short(p).lower().replace(" ", ""), i)))
        lx0, lx1 = BOX_L
        rx0, rx1 = BOX_R
        if b < 2:
            on = "2nd Harmonic" if b == 0 else "3rd Harmonic"
            works = "2nd Works On" if b == 0 else "3rd Works On"
            tx, ty = lx0 + 58, y0 + 126
            wg.append(dict(kind="toggle", param=on, cx=tx, cy=ty, size=TOG, on="tog_red_up.png", off="tog_red_down.png"))
            wg.append(dict(kind="led", param=on, cx=lx0 + 152, cy=y0 + 126, size=LED, strip="led_amber.png"))
            # Works On: a three-way bat toggle, M - LR - S style
            cx, cy = (rx0 + rx1) // 2, y0 + 98
            wg.append(dict(kind="lever", param=works, cx=cx, cy=cy, size=TOG + 6, strip="tog3_blue.png", frames=3))
            for i, (t, dx, dy) in enumerate((("Both", 0, -62), ("L / Mid", -92, 0), ("R / Side", 92, 0))):
                w = int(text_w(font(FONT_SEMI, 17), t)) + 20
                wg.append(dict(kind="legend", param=works, idx=i, n=3, x=int(cx + dx - w / 2), y=int(cy + dy - 14), w=w, h=28, text=t,
                               img="lg_works%d_%d" % (b, i)))
        else:
            cols = (("Signal Path", "tog_red", ("Parallel", "Serial"), (0, 1)),
                    ("Stereo Mode", "tog_blue", ("L / R", "Mid / Side"), (0, 1)),
                    ("Quality", "tog_chrome", ("HQ 2x", "Eco"), (1, 0)))
            colw = (rx1 - rx0) // 3
            for k, (p, base, (top, bot), (itop, ibot)) in enumerate(cols):
                cx, cy = rx0 + colw // 2 + colw * k, y0 + 86
                up_is_on = itop == 1
                wg.append(dict(kind="toggle", param=p, cx=cx, cy=cy, size=TOG - 8,
                               on=base + ("_up.png" if up_is_on else "_down.png"), off=base + ("_down.png" if up_is_on else "_up.png")))
                for t, idx, ly in ((top, itop, cy - 51), (bot, ibot, cy + 49)):
                    w = int(text_w(font(FONT_SEMI, 16), t)) + 18
                    wg.append(dict(kind="legend", param=p, idx=idx, n=2, x=int(cx - w / 2), y=int(ly - 13), w=w, h=26, text=t, size=16,
                                   img="lg_%s_%d" % (p.split()[0].lower(), idx)))
    return wg


def knob_cell_bounds(wd):
    half = SEL_HALF if wd["kind"] == "sel" else CELL_W // 2
    return (wd["cx"] - half, wd["y0"] + CELL_TOP, 2 * half, CELL_BOT - CELL_TOP)


def qrect(b):
    y0 = BAND_Y[b]
    return "%d %d %d %d" % (BOX_M[0] - QPAD, y0 - QPAD, BOX_M[1] - BOX_M[0] + 2 * QPAD, BAND_H + 2 * QPAD)


# ------------------------------------------------------------------------------------------------------------------
# The faceplate
# ------------------------------------------------------------------------------------------------------------------
def faceplate():
    w, h = W * BS, HT * BS
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    t = yy / h
    base = np.array(PANEL, np.float32)
    top = np.array(PANEL_HI, np.float32)
    bot = np.array(PANEL_LO, np.float32)
    rgb = np.where(t[..., None] < 0.5, top + (base - top) * (t[..., None] / 0.5), base + (bot - base) * ((t[..., None] - 0.5) / 0.5))
    # a soft sheen across the upper third and a faint vignette, plus a whisper of brushed grain
    sheen = np.exp(-((yy / h - 0.18) ** 2) / 0.02) * 6
    vign = 1.0 - 0.07 * (((xx / w - 0.5) * 1.8) ** 2 + ((yy / h - 0.5) * 1.4) ** 2)
    rng = np.random.default_rng(3)
    grain = np.repeat(rng.normal(0, 1, (h, 1)).astype(np.float32), w, axis=1) * 0.9 + rng.normal(0, 1, (h, w)).astype(np.float32) * 0.6
    rgb = (rgb + sheen[..., None] + grain[..., None]) * vign[..., None]
    im = Image.fromarray(np.clip(rgb, 0, 255).astype(np.uint8)).convert("RGBA")
    d = ImageDraw.Draw(im)
    # the faceplate's edges
    d.line([(0, BS), (w, BS)], fill=(255, 214, 120, 255), width=BS * 2)
    d.line([(0, h - BS * 2), (w, h - BS * 2)], fill=(170, 106, 18, 255), width=BS * 3)
    # rack ears: oval slots and the handle screws
    for ex in (29, W - 29):
        for ey in (62, HT - 62):
            sh = Image.new("L", (w, h), 0)
            ImageDraw.Draw(sh).rounded_rectangle([(ex - 19) * BS, (ey - 10) * BS, (ex + 19) * BS, (ey + 10) * BS], radius=10 * BS, fill=255)
            im.alpha_composite(blur_shadow(sh, BS * 1.5, 0.5, (90, 50, 0)), (0, BS))
            d = ImageDraw.Draw(im)
            d.rounded_rectangle([(ex - 19) * BS, (ey - 10) * BS, (ex + 19) * BS, (ey + 10) * BS], radius=10 * BS, fill=rgba(SLOT))
            d.arc([(ex - 19) * BS, (ey - 10) * BS, (ex + 19) * BS, (ey + 10) * BS], 20, 160, fill=(255, 206, 120, 200), width=BS)
        for ey in (HT // 2 - 96, HT // 2 + 96):
            r = 11
            d.ellipse([(ex - r) * BS, (ey - r) * BS, (ex + r) * BS, (ey + r) * BS], fill=(168, 110, 22, 255))
            d.ellipse([(ex - r + 2) * BS, (ey - r + 2) * BS, (ex + r - 2) * BS, (ey + r - 2) * BS], fill=rgba(SLOT))
            d.arc([(ex - r) * BS, (ey - r) * BS, (ex + r) * BS, (ey + r) * BS], 20, 160, fill=(255, 210, 130, 220), width=BS)
    return im


def section_box(d, x0, y0, x1, y1):
    d.rounded_rectangle([x0 * BS, y0 * BS, x1 * BS, y1 * BS], radius=14 * BS, outline=rgba(LINE), width=int(2.4 * BS))


def crate_mark(im, x, y, s, col, a=255):
    """Our mark's record crate, filled: two sleeves standing in a slatted crate with a hand hole. Top left at x, y; it
    is 32 x 30 units of s pixels. Drawn at 4 x into a mask and laid on im (RGB or RGBA) in col."""
    k = 4
    u = s * k
    w, h = int(32 * u) + k, int(30 * u) + k
    m = Image.new("L", (w, h), 0)
    md = ImageDraw.Draw(m)
    md.rectangle([6 * u, 0, 26 * u, 6 * u], fill=255)                                     # the sleeves
    md.rectangle([2 * u, 4 * u, 30 * u, 10 * u], fill=255)
    md.rectangle([0, 9 * u, 32 * u, 30 * u], fill=255)                                     # the crate
    for j in range(3):
        md.rectangle([3 * u, (13 + j * 6) * u, 29 * u, (14.5 + j * 6) * u], fill=0)         # slats
    md.rounded_rectangle([11 * u, 11 * u, 21 * u, 14 * u], radius=u, fill=0)              # hand hole
    m = m.resize((max(1, w // k), max(1, h // k)), Image.LANCZOS)
    m = m.point(lambda v: v * a // 255)
    pos = (int(round(x)), int(round(y)))
    if im.mode == "RGBA":
        lay = Image.new("RGBA", m.size, tuple(col[:3]) + (0,))
        lay.putalpha(m)
        im.alpha_composite(lay, pos)
    else:
        im.paste(tuple(col[:3]), pos + (pos[0] + m.width, pos[1] + m.height), m)


def print_text(d, xy, text, size, fill=INK, path=FONT_SEMI, anchor="mm", track=0.0):
    f = font(path, size * BS)
    if not track:
        d.text((xy[0] * BS, xy[1] * BS), text, font=f, fill=rgba(fill), anchor=anchor)
        return
    widths = [d.textlength(ch, font=f) for ch in text]
    total = sum(widths) + track * BS * (len(text) - 1)
    x = xy[0] * BS - (total / 2 if anchor[0] == "m" else 0)
    for ch, cw in zip(text, widths):
        d.text((x, xy[1] * BS), ch, font=f, fill=rgba(fill), anchor="l" + anchor[1])
        x += cw + track * BS


def scale_ring(d, cx, cy, r, dots=29):
    """The hardware's dotted scale: 270 degrees of dots, a bigger one every quarter, a triangle at each end."""
    for i in range(dots):
        ang = -SWEEP / 2 + SWEEP * i / (dots - 1)
        if i in (0, dots - 1):
            continue
        big_dot = i % 7 == 0
        x, y = polar(cx, cy, r, ang)
        rr = 2.4 if big_dot else 1.7
        d.ellipse([(x - rr) * BS, (y - rr) * BS, (x + rr) * BS, (y + rr) * BS], fill=rgba(INK))
    for ang in (-SWEEP / 2, SWEEP / 2):          # the hardware's little end marks: solid triangles pointing up
        tx, ty = polar(cx, cy, r, ang)
        ty += 7
        s = 5.2
        d.polygon([(tx * BS, (ty - s) * BS), ((tx - s) * BS, (ty + s * 0.75) * BS), ((tx + s) * BS, (ty + s * 0.75) * BS)], fill=rgba(INK))


def selector_ticks(d, cx, cy, n):
    for i in range(n):
        x0, y0 = polar(cx, cy, 40, SEL_ANG[i])
        x1, y1 = polar(cx, cy, 47, SEL_ANG[i])
        d.line([(x0 * BS, y0 * BS), (x1 * BS, y1 * BS)], fill=rgba(INK), width=int(2.2 * BS))


def value_pill(d, cx, cy):
    x0, y0 = cx - PILL_W / 2, cy - PILL_H / 2
    d.rounded_rectangle([x0 * BS, y0 * BS, (x0 + PILL_W) * BS, (y0 + PILL_H) * BS], radius=PILL_H * BS // 2, fill=rgba(PILL))
    d.line([((x0 + 12) * BS, (y0 + PILL_H - 1) * BS), ((x0 + PILL_W - 12) * BS, (y0 + PILL_H - 1) * BS)], fill=(255, 210, 120, 110),
           width=BS)


def up_arrow(d, x, y, h=20):
    d.line([(x * BS, (y + h / 2) * BS), (x * BS, (y - h / 2 + 4) * BS)], fill=rgba(INK), width=int(2.2 * BS))
    d.polygon([((x - 5) * BS, (y - h / 2 + 6) * BS), ((x + 5) * BS, (y - h / 2 + 6) * BS), (x * BS, (y - h / 2 - 3) * BS)], fill=rgba(INK))


def draw_main():
    im = faceplate()
    # A shallow engraved channel under each Q-Link frame. The MPC draws the frame in orange; on a gold panel it needs
    # a darker bed to show. Unlit, it reads as a recess round the knob box.
    groove = Image.new("RGBA", im.size, (0, 0, 0, 0))
    gd = ImageDraw.Draw(groove)
    for b in range(len(BAND_Y)):
        x, y, w, h = map(int, qrect(b).split())
        gd.rounded_rectangle([(x - 1) * BS, (y - 1) * BS, (x + w + 1) * BS, (y + h + 1) * BS], radius=11 * BS,
                             outline=(92, 52, 6, 100), width=5 * BS)
    im.alpha_composite(groove.filter(ImageFilter.GaussianBlur(0.7 * BS)))
    d = ImageDraw.Draw(im)
    for b, y0 in enumerate(BAND_Y):
        y1 = y0 + BAND_H
        for x0, x1 in (BOX_L, BOX_M, BOX_R):
            section_box(d, x0, y0, x1, y1)
        # knob names, scales, value windows
        for k, p in enumerate(band_knobs(b)):
            cx = cell_cx(k)
            if k < 3:
                print_text(d, (cx, y0 + NAME_CY), KNOB_NAMES[short(p)], 21)
                scale_ring(d, cx, y0 + KNOB_CY, RING_R)
                value_pill(d, cx, y0 + PILL_CY)
            else:   # a rotary selector: its positions are printed round it, its name underneath (like the hardware's captions)
                selector_ticks(d, cx, y0 + SEL_CY, 4)
                print_text(d, (cx, y0 + PILL_CY + 2), KNOB_NAMES[short(p)], 21)
        lx0, lx1 = BOX_L
        rx0, rx1 = BOX_R
        if b < 2:
            print_text(d, (lx0 + 18, y0 + 30), "2nd Harmonic" if b == 0 else "3rd Harmonic", 25, anchor="lm")
            print_text(d, (lx0 + 19, y0 + 56), "FET  ·  even" if b == 0 else "Zener  ·  odd", 17, INK_SOFT, FONT_MED, anchor="lm")
            print_text(d, (lx0 + 102, y0 + 126), "In", 20, anchor="lm")
            up_arrow(d, lx0 + 128, y0 + 126)
            print_text(d, ((rx0 + rx1) / 2, y0 + 170), "Works On", 17)
            # the Works On toggle's position ticks, like the hardware's M - LR - S switch
            cx, cy = (rx0 + rx1) // 2, y0 + 98
            for dx, dy in ((0, -1), (-1, 0), (1, 0)):
                d.line([((cx + dx * 34) * BS, (cy + dy * 34) * BS), ((cx + dx * 44) * BS, (cy + dy * 44) * BS)], fill=rgba(INK),
                       width=int(2.4 * BS))
        else:
            # the badge
            bx0, by0, bx1, by1 = lx0 + 16, y0 + 18, lx1 - 16, y0 + 82
            d.rounded_rectangle([bx0 * BS, by0 * BS, bx1 * BS, by1 * BS], radius=12 * BS, outline=rgba(LINE), width=int(2.6 * BS))
            print_text(d, ((bx0 + bx1) / 2, (by0 + by1) / 2 + 1), "HarmonicFet", 30)
            print_text(d, ((lx0 + lx1) / 2, y0 + 100), "HARMONIC GENERATOR", 12.5, INK_SOFT, FONT_MED, track=1.6)
            # power lamp
            lpx, lpy = lx0 + 38, y0 + 140
            lamp = layer(80 * SS, 80 * SS)
            g = disc(80 * SS, 40 * SS, 40 * SS, 30 * SS)
            glow = Image.new("RGBA", lamp.size, (255, 60, 30, 0))
            glow.putalpha(g.point(lambda v: int(v * 0.45)))
            lamp.alpha_composite(glow.filter(ImageFilter.GaussianBlur(8 * SS)))
            ImageDraw.Draw(lamp).ellipse([24 * SS, 24 * SS, 56 * SS, 56 * SS], fill=(150, 150, 156, 255))
            lamp.alpha_composite(chrome_disc(80 * SS, 40 * SS, 40 * SS, 15 * SS, (240, 240, 244), (110, 110, 116)))
            lamp.alpha_composite(jewel(80 * SS, 40 * SS, 40 * SS, 11 * SS, (236, 40, 26)))
            lamp = down(lamp, 80 * BS, 80 * BS)
            im.alpha_composite(lamp, ((lpx - 40) * BS, (lpy - 40) * BS))
            d = ImageDraw.Draw(im)
            print_text(d, (lpx, y0 + 170), "Power", 14, INK_SOFT, FONT_MED)
            # our mark beside the lamp: the crate over GREASYCRATEZ
            cs = 0.66
            crate_mark(im, (lx0 + 128 - 16 * cs) * BS, (y0 + 124) * BS, cs * BS, INK)
            d = ImageDraw.Draw(im)
            print_text(d, (lx0 + 128, y0 + 160), "GREASYCRATEZ", 14, INK, FONT_SEMI, track=1.4)
            colw = (rx1 - rx0) // 3
            for k, cap in enumerate(("Path", "Stereo", "Quality")):
                print_text(d, (rx0 + colw / 2 + colw * k, y0 + 168), cap, 17)
            for k in (1, 2):
                xk = rx0 + colw * k
                for yy in range(y0 + 30, y0 + 160, 8):
                    d.ellipse([(xk - 1) * BS, (yy - 1) * BS, (xk + 1) * BS, (yy + 1) * BS], fill=rgba(INK_SOFT))
    return im


# ------------------------------------------------------------------------------------------------------------------
# TUI
# ------------------------------------------------------------------------------------------------------------------
FONT_NAME = "Titillium Web"


def label(kind, colour, height, just="horizontallyCentred verticallyCentred", style="SemiBold", handle="Data"):
    return Obj([("version", 1),
                ("textStyle", obj(("version", 1),
                                  ("font", obj(("version", 1), ("name", FONT_NAME), ("style", style), ("height", float(height)))),
                                  ("colour", colour), ("justification", just), ("case", "Original"))),
                ("type", kind), ("handleName", handle)])


def focus_child(w, h):
    return entry("focus", "Focus", obj(("version", 1), ("backgroundColour", "22ffffff"), ("outlineColour", argb(INK)),
                                       ("backgroundInset", 2.0), ("outlineThickness", 1.5)),
                 "0 0 %d %d" % (w, h), "No", "Show", "WhenFocussed")


def acts(qlink=True):
    a = []
    if qlink:
        a.append(action("Mouse Down", "Q-Link", "Data", ""))
    a.append(action("Double Click", "Show Overlay", "Data", "knob overlay"))
    a.append(action("Enter Pressed", "Show Overlay", "Data", "knob overlay"))
    return a


def knob_cell_def(strip, size, frames):
    """A knob and its value window. The cell spans the printed name, the scale and the window (all in the background)."""
    w, h = CELL_W, CELL_BOT - CELL_TOP
    kx, ky = (w - size) // 2, KNOB_CY - CELL_TOP - size // 2
    vy = PILL_CY - CELL_TOP - PILL_H // 2
    children = [focus_child(w, h),
                entry("knob", "Knob", knob_filmstrip_data(strip, frames), "%d %d %d %d" % (kx, ky, size, size), "No", "Show", "Always"),
                entry("value", "Label", label("Value", argb(VALUE), 18.0), "%d %d %d %d" % ((w - PILL_W) // 2 + 2, vy, PILL_W - 4, PILL_H),
                      "No", "Show", "Always")]
    return component_definition(acts(), children, "00000000")


def selector_cell_def(strip, size, frames):
    """A rotary selector: the knob only (its lit legend shows the choice; the legends are separate buttons)."""
    w, h = 2 * SEL_HALF, CELL_BOT - CELL_TOP
    kx, ky = (w - size) // 2, SEL_CY - CELL_TOP - size // 2
    children = [focus_child(w, h),
                entry("knob", "Knob", knob_filmstrip_data(strip, frames), "%d %d %d %d" % (kx, ky, size, size), "No", "Show", "Always")]
    return component_definition(acts(), children, "00000000")


def lever_def(strip, size, frames):
    children = [focus_child(size, size),
                entry("lever", "Knob", knob_filmstrip_data(strip, frames, drag="Horizontal"), "0 0 %d %d" % (size, size),
                      "No", "Show", "Always")]
    return component_definition(acts(), children, "00000000")


def build_tui(widgets):
    defs = [("knob_beak", knob_cell_def("knob_beak.png", KNOB_IMG, 127)),
            ("knob_sel", selector_cell_def("knob_sel.png", SEL_IMG, 4)),
            ("lever_tog3_blue", lever_def("tog3_blue.png", TOG + 6, 3)),
            ("knob overlay", overlay_component("KnobOverlay", knob_overlay_data(False), "ff1e150c"))]
    children = []
    for wd in widgets:
        p, k = wd["param"], wd["kind"]
        remap = [("Data", H(p))]
        if k in ("knob", "sel"):
            x, y, w, h = knob_cell_bounds(wd)
            name = "knob_beak" if k == "knob" else "knob_sel"
            children.append(entry(p, name, obj(("version", 1), ("handleName", "Data")), "%d %d %d %d" % (x, y, w, h), "Yes", "Hide",
                                  "Always", remap=remap))
        elif k == "lever":
            s = wd["size"]
            children.append(entry(p + " lever", "lever_tog3_blue", obj(("version", 1), ("handleName", "Data")),
                                  "%d %d %d %d" % (wd["cx"] - s // 2, wd["cy"] - s // 2, s, s), "Yes", "Hide", "Always", remap=remap))
        elif k == "legend":
            children.append(entry("%s %d" % (p, wd["idx"]), "Button", button_data(wd["img"] + "_on.png", wd["img"] + "_off.png", wd["idx"], wd["n"]),
                                  "%d %d %d %d" % (wd["x"], wd["y"], wd["w"], wd["h"]), "No", "Hide", "Always", remap=remap))
        elif k == "toggle":
            s = wd["size"]
            children.append(entry(p, "Button", button_data(wd["on"], wd["off"], 1, 1),
                                  "%d %d %d %d" % (wd["cx"] - s // 2, wd["cy"] - s // 2, s, s), "No", "Hide", "Always", remap=remap))
        elif k == "led":
            s = wd["size"]
            strip = obj(("version", 2), ("imageType", "FilmStrip"), ("colour", "0"), ("image", wd["strip"]), ("numFrames", 2),
                        ("handleName", "Data"))
            children.append(entry(p + " led", "Image", strip, "%d %d %d %d" % (wd["cx"] - s // 2, wd["cy"] - s // 2, s, s), "No", "Hide",
                                  "Always", remap=remap))
    tabs = [obj(("version", 1), ("tabName", "MAIN"), ("fnKeyIndex", 0), ("fnKeySubIndex", 0),
                ("componentDefinition", component_definition([], children, "ff1e150c", bg_image="bg_main.png")),
                ("qlinkBoundsData", [qrect(b) for b in range(3)]))]
    bdefs, bchildren, brects = bent_board.tui_page(bent_spec.SPEC, H)
    defs.extend(bdefs.items())
    tabs.append(obj(("version", 1), ("tabName", "BENT"), ("fnKeyIndex", 1), ("fnKeySubIndex", 0),
                    ("componentDefinition", component_definition([], bchildren, "ff1e150c", bg_image="bg_bent.png")),
                    ("qlinkBoundsData", brects)))
    replacements = [obj(("key", H(n)), ("value", list(ch))) for n, ch in CHOICES.items()]
    replacements += [obj(("key", H(n)), ("value", ["Off", "On"])) for n in BOOLS]
    page = obj(("version", 1),
               ("componentDefinitions", obj(("version", 2), ("importFiles", []),
                                            ("localComponentDefinitions", [obj(("key", k), ("value", v)) for k, v in defs]))),
               ("replacementStrings", replacements),
               ("info", obj(("version", 1), ("type", "CompleteDescription"))),
               ("tabs", tabs))
    return obj(("pageData", page))


def build_qlinks():
    def qmap_rows(rows):
        m = {}
        for r, params in enumerate(rows):
            for c, p in enumerate(params):
                m[13 + c - 4 * r] = P[p]
        return Obj(("Q-Link %d" % q, m.get(q, -1)) for q in range(1, 17))

    main_rows = [band_knobs(b) for b in range(3)]
    entries = [obj(("Tab", 1), ("SubTab", 1), ("Bank Direction", "RowTopDown"), ("Q-Links", qmap_rows(main_rows))),
               obj(("Tab", 2), ("SubTab", 1), ("Bank Direction", "RowTopDown"),
                   ("Q-Links", qmap_rows(bent_board.qlink_rows(bent_spec.SPEC))))]
    prog = qmap_rows([["2nd Drive", "2nd Level", "3rd Drive", "3rd Level"], ["2nd Shape", "3rd Shape", "Mix", "Output"],
                      ["Input", "2nd Focus", "3rd Focus", "Listen To"], ["Gate Bias", "Rectify", "Ring", "Regen"]])
    return obj(("version", 4), ("info", obj(("version", 1), ("type", "CompleteDescription"))),
               ("Screen Mode Q-Links", obj(("version", 4), ("map", entries))),
               ("Program Mode Q-Links", prog))


# ------------------------------------------------------------------------------------------------------------------
# Previews
# ------------------------------------------------------------------------------------------------------------------
DEMO = {"2nd Drive": (0.55, "55 %"), "2nd Level": (0.64, "-3.0 dB"), "2nd Shape": (0.35, "6.9 kHz"), "2nd Focus": (2, "Mid"),
        "3rd Drive": (0.40, "40 %"), "3rd Level": (0.57, "-6.0 dB"), "3rd Shape": (0.15, "11.7 kHz"), "3rd Focus": (3, "High"),
        "Input": (0.33, "0.0 dB"), "Mix": (0.8, "80 %"), "Output": (0.62, "-1.5 dB"), "Listen To": (0, "All"),
        "2nd Harmonic": (1, ""), "3rd Harmonic": (1, ""), "2nd Works On": (0, ""), "3rd Works On": (2, ""),
        "Signal Path": (0, ""), "Stereo Mode": (1, ""), "Quality": (1, "")}


def frame(img, k, frames):
    hh = img.height // frames
    return img.crop((0, k * hh, img.width, (k + 1) * hh))


def render_preview(bg, widgets, assets, qr=None):
    im = bg.copy().convert("RGBA")
    d = ImageDraw.Draw(im)
    vf = font(FONT_SEMI, 18)
    for wd in widgets:
        p, k = wd["param"], wd["kind"]
        v, text = DEMO.get(p, (0, ""))
        if k == "knob":
            s, n = wd["size"], wd["frames"]
            fi = int(round(v * (n - 1))) if n == 127 else int(v)
            im.alpha_composite(frame(assets[wd["strip"]], fi, n), (wd["cx"] - s // 2, wd["cy"] - s // 2))
            d.text((wd["cx"], wd["y0"] + PILL_CY + 1), text, font=vf, fill=rgba(VALUE), anchor="mm")
        elif k == "sel":
            s = wd["size"]
            im.alpha_composite(frame(assets[wd["strip"]], int(v), 4), (wd["cx"] - s // 2, wd["cy"] - s // 2))
        elif k == "lever":
            s = wd["size"]
            im.alpha_composite(frame(assets[wd["strip"]], int(v), wd["frames"]), (wd["cx"] - s // 2, wd["cy"] - s // 2))
        elif k == "legend":
            on = int(v) == wd["idx"]
            im.alpha_composite(assets[wd["img"] + ("_on.png" if on else "_off.png")], (wd["x"], wd["y"]))
        elif k == "toggle":
            s = wd["size"]
            im.alpha_composite(assets[wd["on"] if v >= 0.5 else wd["off"]], (wd["cx"] - s // 2, wd["cy"] - s // 2))
        elif k == "led":
            s = wd["size"]
            im.alpha_composite(frame(assets[wd["strip"]], 1 if v >= 0.5 else 0, 2), (wd["cx"] - s // 2, wd["cy"] - s // 2))
    if qr:
        x, y, w, h = map(int, qr.split())
        d.rounded_rectangle([x, y, x + w, y + h], radius=10, outline=(255, 162, 26, 255), width=3)
    return im


def dump_check(params_json):
    with open(params_json, encoding="utf-8") as f:
        params = json.load(f)["params"]
    names = [p["name"] for p in params]
    if names != PARAMS:
        for i, (a, b) in enumerate(zip(names, PARAMS)):
            if a != b:
                sys.exit('make_skin: parameter %d is "%s", the skin expects "%s"' % (i, a, b))
        sys.exit("make_skin: the plugin has %d parameters, the skin expects %d" % (len(names), len(PARAMS)))
    for p in params:
        if p["name"] in CHOICES and p.get("choices") and p["choices"] != CHOICES[p["name"]]:
            sys.exit("make_skin: choices of %s differ: %s" % (p["name"], p["choices"]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("params")
    ap.add_argument("out")
    ap.add_argument("--preview")
    a = ap.parse_args()
    dump_check(a.params)
    if os.path.isdir(a.out):
        shutil.rmtree(a.out)
    os.makedirs(a.out)
    assets = {}

    def save(name, im):
        assets[name] = im
        im.save(os.path.join(a.out, name), optimize=True)

    save("knob_beak.png", beaked_knob_strip(KNOB_IMG, 127, sweep=SWEEP))
    save("knob_sel.png", beaked_knob_strip(SEL_IMG, 4, angles=SEL_ANG, body=0.31, beak=0.44))
    for col, rgb in (("red", (214, 30, 26)), ("blue", (36, 130, 236)), ("chrome", (232, 232, 236))):
        save("tog_%s_up.png" % col, bat_toggle(TOG - 8, "up", rgb))
        save("tog_%s_down.png" % col, bat_toggle(TOG - 8, "down", rgb))
    red_up, red_down = bat_toggle(TOG, "up", (214, 30, 26)), bat_toggle(TOG, "down", (214, 30, 26))
    strip3 = Image.new("RGBA", (TOG + 6, (TOG + 6) * 3), (0, 0, 0, 0))
    for i, dr in enumerate(("up", "left", "right")):
        strip3.paste(bat_toggle(TOG + 6, dr, (36, 130, 236)), (0, i * (TOG + 6)))
    save("tog3_blue.png", strip3)
    save("led_amber.png", led_strip(LED, AMBER))
    widgets = main_widgets()
    for wd in widgets:
        if wd["kind"] == "toggle" and wd["size"] == TOG:
            wd["on"], wd["off"] = "tog_red_up_l.png", "tog_red_down_l.png"
    save("tog_red_up_l.png", red_up)
    save("tog_red_down_l.png", red_down)
    for wd in widgets:
        if wd["kind"] == "legend" and wd["img"] + "_on.png" not in assets:
            for on in (0, 1):
                save(wd["img"] + ("_on.png" if on else "_off.png"), legend_button(wd["text"], on, wd["w"], wd["h"], wd.get("size", 17)))

    bg_main = down(draw_main(), W, HT)
    bg_main.convert("RGB").save(os.path.join(a.out, "bg_main.png"), optimize=True)
    bg_bent = bent_board.render_page(bent_spec.SPEC)
    bg_bent.save(os.path.join(a.out, "bg_bent.png"), optimize=True)
    for n, im in bent_board.make_assets(bent_spec.SPEC).items():
        save(n, im)

    with open(os.path.join(a.out, "TUI.json"), "w", encoding="utf-8", newline="\n") as f:
        f.write(dump_json(build_tui(widgets)) + "\n")
    with open(os.path.join(a.out, "Q-Links.json"), "w", encoding="utf-8", newline="\n") as f:
        f.write(dump_json(build_qlinks()) + "\n")

    if a.preview:
        os.makedirs(a.preview, exist_ok=True)
        render_preview(bg_main, widgets, assets, qrect(0)).convert("RGB").save(os.path.join(a.preview, "HarmonicFet - MAIN.png"))
        bent_board.page_with_widgets(bg_bent, bent_spec.SPEC, assets, bent_spec.DEMO).convert("RGB").save(
            os.path.join(a.preview, "HarmonicFet - BENT.png"))
    total = sum(os.path.getsize(os.path.join(a.out, n)) for n in os.listdir(a.out))
    print("make_skin: %d files, %.1f KB" % (len(os.listdir(a.out)), total / 1024))


if __name__ == "__main__":
    main()
