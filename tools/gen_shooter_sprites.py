#!/usr/bin/env python3
"""Paint the shooter game's battlefield art and emit it as LVGL image data.

The figures are drawn procedurally: each body part, wall or barrel is placed as a
shape carrying a *material* id, one shading pass expands each material into a
three-step ramp lit from the upper-left, and a final pass outlines the silhouette.
At these sizes every pixel counts, so proportions are edited as numbers instead of
hand-counted ASCII art.

Each figure is rasterised at the box the engine gives that entity (`SLOT_*`) and
stored as ARGB8888 *premultiplied* — LVGL 9's cheapest source blend on this target:
no colour convert, and no temporary recolor buffer per frame.

Outputs:

    assets/images/shooter_sprites.h                 extern lv_image_dsc_t list
    assets/images/shooter_sprites.c                 pixel maps + descriptors
    assets/images/shooter_sprites_preview.png       4x contact sheet
    assets/images/shooter_battlefield_preview.png   2x mock of the real layout

    python3 tools/gen_shooter_sprites.py                 sprites + previews
    python3 tools/gen_shooter_sprites.py --preview-only  previews only

Standard library only, like tools/check_repo.py.
"""

import argparse
import math
import os
import struct
import zlib

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
IMAGE_DIR = os.path.join(REPO_ROOT, "assets", "images")

# An ARGB8888 pixel is the uint32 0xAARRGGBB, i.e. B,G,R,A in memory (checked
# against the vendored LVGL 9.5 headers). The descriptors below assign LVGL's own
# symbolic magic/format/flags, so a future LVGL that renames one fails at compile
# time instead of drawing garbage.

# Engine geometry, mirrored from main/shooter_game.h with the same formulas, so a
# change there shows up here as a wrong-sized canvas rather than stale art.
SG_FIELD_W, SG_FIELD_H = 320, 240
SG_HUD_H = 24
SG_SHOP_H = 60                    # 底部武器条:图标 + 名字 + 价格三行
SG_SHOP_TOP = SG_FIELD_H - SG_SHOP_H
SG_LANE_TOP = SG_HUD_H + 4
SG_LANE_COUNT = 3
SG_LANE_H = (SG_SHOP_TOP - 4 - SG_LANE_TOP) // SG_LANE_COUNT
SG_HOUSE_X, SG_HOUSE_W = 4, 28
SG_PLAYER_X, SG_PLAYER_W, SG_PLAYER_H = 40, 20, 28
SG_MUZZLE_X = SG_PLAYER_X + SG_PLAYER_W      # bullet and flash spawn column

# main/shooter_game.c draws each entity in a fixed box; art that overflows its box
# is an error here rather than a clipped figure on the panel.
SLOT_ZOMBIE = (18, 30)
SLOT_GIANT = (26, 36)
SLOT_PLAYER = (SG_PLAYER_W, SG_PLAYER_H)
SLOT_HOUSE = (SG_HOUSE_W, SG_SHOP_TOP - SG_LANE_TOP - 2)
SLOT_BULLET = (6, 3)
SLOT_FX = (24, 24)
SLOT_SHOP_ICON = (40, SG_SHOP_H - 46)        # 图标行,剩下两行给名字和价格

# 滚筒与卡片的画布就是 main/shooter_game.c 里 sg_hazard_info / sg_card_info 的
# 碰撞盒:引擎往哪条线判定"蹭到小人",美术就得在那条线上结束。
SLOT_HAZARD = (20, 20)
SLOT_CARD = (14, 18)

# Held weapons live on a wide canvas that the app shifts 8 px left of the shooter's
# box, so the barrel tip lands on the engine's bullet spawn column and rounds leave
# the muzzle instead of appearing halfway down the barrel.
SLOT_HELD = (40, SG_PLAYER_H)
HELD_BODY_X = 8                              # body column inside the held canvas
HELD_ORIGIN_X = SG_PLAYER_X - HELD_BODY_X    # canvas origin on the field
HELD_MUZZLE_X = SG_MUZZLE_X - HELD_ORIGIN_X  # barrel tip column in the canvas
HELD_HAND_Y = 15                             # barrel line, matching the shooter's hands

# Fireball centre inside the muzzle-flash canvas, same absolute column idea.
MUZZLE_FLASH_X = 8

PREVIEW_SHEET_SCALE = 4
PREVIEW_MOCK_SCALE = 2

BG_FIELD = (26, 34, 48, 255)
BG_FIELD_ALT = (29, 38, 54, 255)
BG_HUD = (18, 22, 31, 255)
BG_SHOP = (15, 20, 29, 255)
BG_CELL = (30, 42, 60, 255)
EDGE_LANE = (39, 50, 74, 255)
EDGE_SHEET = (242, 193, 78, 255)


def rgb(hex_string, alpha=255):
    s = hex_string.lstrip("#")
    return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), alpha)


# Materials are (highlight, mid, shadow); the outline colour is per figure.
# The field background is dark (0x1A2230), so every mid tone has to stay well
# above it or the figure dissolves into the lane. The house keeps the flat-colour
# identity of the old rectangle art (0xA9682F). Two groups deliberately do not.
# The zombie ramps: a film corpse is ashen, not cartoon green, so skin sits on a
# grey ramp with a green cast and rot, dried blood and exposed rib each get a ramp
# of their own — a wound drawn with the skin ramp reads as a shadow, not an injury.
# The soldier ramps: the pale jacket is gone. A coyote plate carrier is now the
# lightest mass on the figure, which is what keeps an olive-helmeted, camo-clad
# operator off the dark field. The gun ramps: a real firearm is blued steel, walnut
# and glass-filled polymer, all of which are far darker than the carrier it is held
# against, so gunmetal/walnut/polymer read as S/W/N and the near-white "steel" of
# the first sprite pass is gone. What stays bright on a gun is the single specular
# row that shine() lays on top.
MATERIALS = {
    "Z": (rgb("ccd3c4"), rgb("97a091"), rgb("61695c")),   # zombie skin, ashen grey-green
    "z": (rgb("adb89f"), rgb("79846c"), rgb("4b5443")),   # giant skin, colder and darker
    "Q": (rgb("5a606c"), rgb("3b404a"), rgb("22262d")),   # torn shirt, filthy cotton
    "O": (rgb("3a3342"), rgb("221c28"), rgb("0d0a11")),   # sunken eye socket
    "X": (rgb("6d7a5c"), rgb("4d5840"), rgb("333b2b")),   # creases: ribs, tendons, knuckles
    "E": (rgb("6f5c70"), rgb("4d3e4f"), rgb("2c2331")),   # necrotic rot and bruise
    "D": (rgb("a8483c"), rgb("6f2a24"), rgb("3d1310")),   # blood, fresh over dried
    "V": (rgb("c7ad7c"), rgb("967c55"), rgb("65523b")),   # plate carrier, coyote tan
    "P": (rgb("a9906a"), rgb("7b684a"), rgb("524434")),   # pouches and belt, worn nylon
    "H": (rgb("8e9973"), rgb("646d4d"), rgb("414833")),   # helmet shell, olive drab
    "C": (rgb("7f8e68"), rgb("5c6a4a"), rgb("3d4634")),   # camo uniform
    "c": (rgb("57654b"), rgb("3c4833"), rgb("272f22")),   # camo shadow patches
    "G": (rgb("c3e6f7"), rgb("4d84a6"), rgb("1f3d51")),   # ballistic goggles
    "M": (rgb("4a505c"), rgb("2c313c"), rgb("161a22")),   # balaclava, rubber, knee pads
    "J": (rgb("6f5a49"), rgb("4a3a2f"), rgb("2b211b")),   # shooter's leather gloves
    "R": (rgb("7b7387"), rgb("4f495c"), rgb("2e2a38")),   # zombie trousers
    "L": (rgb("b8905e"), rgb("82613f"), rgb("54402b")),   # leather
    "T": (rgb("e2705f"), rgb("b04a3f"), rgb("742c26")),   # roof tile
    "A": (rgb("e6bd8f"), rgb("b87b3d"), rgb("7d5127")),   # adobe wall
    "S": (rgb("94a2b5"), rgb("555f6f"), rgb("262c36")),   # gunmetal: blued/parkerized steel
    "W": (rgb("b5804a"), rgb("7c5230"), rgb("452c17")),   # walnut stock
    "N": (rgb("454a54"), rgb("2a2d34"), rgb("14161b")),   # gun polymer and furniture
    "B": (rgb("514a5c"), rgb("312c39"), rgb("1a1720")),   # shoes, hair, foundation
    "Y": (rgb("fff0b4"), rgb("ffd25e"), rgb("e8a830")),   # brass
    "k": (rgb("f0f4fa"), rgb("c8d2e0"), rgb("8c98aa")),   # bone
    "u": (rgb("c25a52"), rgb("8e3a36"), rgb("5e2422")),   # mouth
    "d": (rgb("6d6178"), rgb("4a4055"), rgb("2f2839")),   # door
    "h": (rgb("fff8d8"), rgb("ffe39a"), rgb("d8a83c")),   # lit window
}

# Damage poses are whole-figure palette shifts, so one drawing serves every frame.
# The mix is strong on purpose: the old flat art swapped to 0xE8FFE2, and a subtle
# tint would read as no feedback at all on the panel. It aims at red rather than
# white because an ashen corpse is already close to white — mixing it toward
# FLASH_TOWARD = white erases the ramp and the hit frame becomes a blank block,
# while a red mix keeps every crease readable. Only the zombies get a tinted
# frame — the shooter's damage cue is an invulnerability blink, because a single
# tinted body could not also carry whichever gun is equipped.
FLASH_TOWARD = rgb("ff5a3c")
FLASH_MIX = 150
# ... and the near-black tones are left alone. Mixing the contour as well lifts the
# outline into the body it is supposed to separate, which is how the first film-
# zombie hit frame came out as one flat salmon block.
FLASH_KEEP_BELOW = 48


def luma(color):
    return (color[0] * 77 + color[1] * 151 + color[2] * 28) >> 8


def mix_toward(color, toward, amount):
    inv = 255 - amount
    return ((color[0] * amount + toward[0] * inv) // 255,
            (color[1] * amount + toward[1] * inv) // 255,
            (color[2] * amount + toward[2] * inv) // 255,
            color[3])


class Figure:
    """Material-id canvas plus the passes that turn it into shaded RGBA pixels."""

    def __init__(self, width, height, outline, seed=1, materials=None):
        self.w, self.h = width, height
        self.outline = outline
        self.seed = seed
        self.materials = dict(MATERIALS)
        if materials:
            self.materials.update(materials)
        self.ids = [[" "] * width for _ in range(height)]
        self.fixed = {}          # (x, y) -> RGBA, drawn verbatim (pupils, cores)
        self._grids = {}

    # --- shapes ---
    def put(self, x, y, material):
        if 0 <= x < self.w and 0 <= y < self.h:
            self.ids[y][x] = material
            self.fixed.pop((x, y), None)
            self._grids.clear()

    def dot(self, x, y, color):
        """Direct RGBA, bypassing the shading pass."""
        self.paste(int(round(x)), int(round(y)), color)

    def paste(self, x, y, color):
        if 0 <= x < self.w and 0 <= y < self.h:
            self.ids[y][x] = "#"
            self.fixed[(x, y)] = color
            self._grids.clear()

    def rect(self, x0, y0, x1, y1, material):
        for y in range(int(round(y0)), int(round(y1)) + 1):
            for x in range(int(round(x0)), int(round(x1)) + 1):
                self.put(x, y, material)

    def clear(self, x0, y0, x1, y1):
        self.rect(x0, y0, x1, y1, " ")

    def trapezoid(self, y0, w0, y1, w1, material, cx=None):
        cx = cx if cx is not None else (self.w - 1) / 2.0
        steps = max(y1 - y0, 1)
        for i, y in enumerate(range(int(y0), int(y1) + 1)):
            half = (w0 + (w1 - w0) * (i / steps)) / 2.0
            for x in range(int(round(cx - half)), int(round(cx + half)) + 1):
                self.put(x, y, material)

    def ellipse(self, cx, cy, rx, ry, material, lean=0.0):
        for y in range(int(cy - ry) - 1, int(cy + ry) + 2):
            dy = (y - cy) / ry if ry else 0.0
            if abs(dy) > 1:
                continue
            span = rx * math.sqrt(max(0.0, 1 - dy * dy))
            shift = lean * dy
            for x in range(int(round(cx - span + shift)),
                           int(round(cx + span + shift)) + 1):
                self.put(x, y, material)

    def limb(self, x0, y0, x1, y1, thickness, material):
        """Straight round-capped stroke: arms, legs, and the odd barrel."""
        r = thickness / 2.0
        steps = max(int(abs(x1 - x0)), int(abs(y1 - y0)), 1)
        for i in range(steps + 1):
            t = i / steps
            cx, cy = x0 + (x1 - x0) * t, y0 + (y1 - y0) * t
            for y in range(int(cy - r) - 1, int(cy + r) + 2):
                for x in range(int(cx - r) - 1, int(cx + r) + 2):
                    if (x - cx) ** 2 + (y - cy) ** 2 <= r * r + 0.4:
                        self.put(x, y, material)

    def jagged(self, y, x0, x1, material, depth=2):
        """Torn hem: columns cut to a deterministic pseudo-random depth."""
        for x in range(int(x0), int(x1) + 1):
            d = (x * 7 + self.seed * 13) % (depth + 1)
            for yy in range(int(y), int(y) + d + 1):
                self.put(x, yy, material)

    # --- finish ---
    def _noise(self, x, y):
        return ((x * 31 + y * 17 + self.seed * 53) % 11) / 10.0 - 0.5

    def _base_grid(self):
        out = [[None] * self.w for _ in range(self.h)]
        bounds = {}
        for y in range(self.h):
            for x in range(self.w):
                m = self.ids[y][x]
                if m in (" ", "#"):
                    continue
                lo_x, hi_x, lo_y, hi_y = bounds.get(m, (x, x, y, y))
                bounds[m] = (min(lo_x, x), max(hi_x, x), min(lo_y, y), max(hi_y, y))
        for y in range(self.h):
            for x in range(self.w):
                m = self.ids[y][x]
                if m == " ":
                    continue
                if m == "#":
                    out[y][x] = self.fixed[(x, y)]
                    continue
                hi, mid, lo = self.materials[m]
                bx0, bx1, by0, by1 = bounds[m]
                spanx, spany = max(bx1 - bx0, 1), max(by1 - by0, 1)
                key = -(((x - bx0) / spanx - 0.5) * 1.15
                        + ((y - by0) / spany - 0.5) * 1.15)
                key += self._noise(x, y) * 0.45
                if y >= by1:
                    key -= 0.5            # contact shadow at the bottom of a part
                if y <= by0:
                    key += 0.4            # top edge catches the light
                out[y][x] = hi if key > 0.30 else lo if key < -0.30 else mid
        ink = [[color is not None for color in row] for row in out]
        for y in range(self.h):
            for x in range(self.w):
                if out[y][x] is not None:
                    continue
                for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                    nx, ny = x + dx, y + dy
                    if 0 <= nx < self.w and 0 <= ny < self.h and ink[ny][nx]:
                        out[y][x] = self.outline
                        break
        return out

    def grid(self, pose="walk"):
        """Rendered RGBA grid for a pose: walk, hit."""
        cached = self._grids.get(pose)
        if cached is not None:
            return cached
        base = self._base_grid()
        if pose == "walk":
            result = base
        elif pose == "hit":
            result = [[None if color is None else
                       (color if luma(color) < FLASH_KEEP_BELOW
                        else mix_toward(color, FLASH_TOWARD, FLASH_MIX))
                       for color in row] for row in base]
        else:
            raise SystemExit(f"unknown pose {pose!r}")
        self._grids[pose] = result
        return result

    def blit_onto(self, target, ox, oy, pose="walk"):
        """Copy this figure's pixels into another canvas, skipping transparency.

        The source figure's own outline travels with it, which is what keeps a
        prop readable where it lands on top of the body that holds it.
        """
        for y, row in enumerate(self.grid(pose)):
            for x, color in enumerate(row):
                if color is not None:
                    target.paste(ox + x, oy + y, color)

    def ink_box(self, pose="walk"):
        xs, ys = [], []
        for y, row in enumerate(self.grid(pose)):
            for x, color in enumerate(row):
                if color is not None:
                    xs.append(x)
                    ys.append(y)
        if not xs:
            raise SystemExit("figure has no pixels to place")
        return min(xs), min(ys), max(xs), max(ys)


def dither(f, base, alt, step=7, keep=2):
    """Scatter one material inside another: camo patches, mottled rot.

    The shading pass only knows whole materials, so a pattern has to be laid as
    cell ids before it runs. The hash is the same kind jagged() uses, so a rerun
    never reflows the patches, and only cells still carrying `base` are touched,
    which keeps wounds, sockets and blood drawn earlier intact.
    """
    for y in range(f.h):
        for x in range(f.w):
            if f.ids[y][x] == base and (x * 5 + y * 3 + f.seed * 7) % step < keep:
                f.put(x, y, alt)


# --------------------------------------------------------------------------- figures

def zombie():
    """Shambling corpse drawn in the language of horror film, not of a cartoon.

    Four things sell it at 18x30: a spine curved far enough that the skull sits
    forward of the hips instead of on top of them, two arms that leave the torso
    silhouette so the hands are never lost against it, a chest that has eaten
    through its own shirt -- ribs, a rot patch, dried blood -- and bare shins under
    trousers torn at the hem. The head is gaunt rather than oversized, the eye
    reduced to a pinpoint in a black socket, the jaw hanging slack with one tooth
    left in it.

    Layer order is the readability, not the anatomy: the reaching arm goes on
    *before* the chest so the chest hides its inner half and only the forearm and
    hand stick out, while the dragging arm is a dark torn sleeve laid *over* the
    pale torso. Two bare limbs of the same material would merge into one block,
    which is what the first draft of this figure did.
    """
    w, h = SLOT_ZOMBIE
    f = Figure(w, h, rgb("0b0e0d"), seed=2)
    # Legs: a shuffling stride, bare shin under a trouser torn at the hem.
    f.rect(1, 27, 5, 29, "B")                             # front foot
    f.rect(9, 27, 13, 29, "B")                            # back foot
    f.limb(4, 21, 3, 27, 2.6, "Z")                        # front shin
    f.limb(11, 21, 12, 27, 2.4, "Z")                      # back shin
    f.rect(2, 18, 6, 21, "R")                             # front thigh
    f.rect(9, 17, 14, 21, "R")                            # back thigh
    f.jagged(21, 9, 14, "R", depth=3)                     # ragged trouser hem
    f.rect(3, 24, 4, 25, "D")                              # blood down the shin
    # Shirt is only what is left on the back: a narrow strip, so the pale torso
    # stays the mass the eye reads and the cloth becomes a torn edge on it.
    f.trapezoid(12, 5.5, 20, 4.0, "Q", cx=14)
    f.jagged(19, 12, 16, "Q", depth=3)
    # Far arm reaching, under the chest, so only its outer half shows.
    f.limb(9, 13, 2, 11.5, 2.2, "Z")
    f.rect(0, 11, 3, 13, "Z")                              # far hand
    f.rect(0, 14, 2, 15, "X")                              # ... fingers dangling
    f.rect(0, 12, 1, 13, "D")                              # ... and the blood on it
    f.ellipse(7, 15.5, 4.6, 5.0, "Z")                       # chest and gut
    f.rect(4, 13, 9, 13, "X")                              # ribs through torn cloth
    f.rect(4, 15, 9, 15, "X")
    f.rect(5, 17, 9, 17, "X")
    f.rect(9, 18, 11, 20, "E")                             # rot on the flank
    f.rect(3, 12, 6, 12, "D")                              # blood at the collarbone
    # Near arm: a thin torn sleeve over the torso, bare fist off the end of it.
    f.limb(11, 15, 6, 19, 1.8, "Q")
    f.ellipse(5, 20, 1.9, 1.7, "Z")                         # near hand
    f.rect(4, 21, 6, 22, "X")                              # knuckles
    f.rect(5, 19, 6, 20, "D")                              # blood on the fist
    # Neck and skull, shoved forward on the curved back.
    f.rect(8, 9, 11, 12, "Z")                              # sinewy neck
    f.ellipse(5.5, 5, 4.0, 4.0, "Z")                       # gaunt skull
    f.rect(6, 1, 9, 2, "B")                                # hair left on the crown
    f.rect(3, 2, 4, 3, "B")                                # ... and one matted patch
    f.rect(2, 3, 4, 5, "O")                                # near socket
    f.rect(6, 3, 8, 4, "O")                                # far socket
    f.dot(3, 4, rgb("eef2e6"))                             # what is left of the eyes
    f.dot(7, 3, rgb("cfd8c8"))
    f.rect(1, 6, 5, 8, "u")                                # jaw hanging slack
    f.rect(2, 6, 4, 6, "k")                                # upper teeth
    f.dot(3, 8, rgb("dfe6d0"))                             # lower teeth
    f.dot(2, 9, rgb("6f2a24"))                             # blood under the chin
    dither(f, "Z", "E", step=13, keep=1)                   # sparse mottling only
    return f


def giant():
    """The same film voice at 26x36: a heavier corpse, gut split open, one arm
    dragging low and one reaching high, trousers torn below the knee. The extra
    rows go into mass rather than height, so it still reads as the same creature
    grown big instead of a different monster."""
    w, h = SLOT_GIANT
    f = Figure(w, h, rgb("0a0d0c"), seed=5, materials={"Z": MATERIALS["z"]})
    u, v = h / 36.0, w / 26.0
    # Legs: thick bare shins under a trouser torn at the hem.
    f.rect(3 * v, 32 * u, 11 * v, 35 * u, "B")                # flat feet
    f.rect(15 * v, 32 * u, 23 * v, 35 * u, "B")
    f.limb(8 * v, 24 * u, 6 * v, 32 * u, 4.6, "Z")
    f.limb(18 * v, 24 * u, 20 * v, 32 * u, 4.4, "Z")
    f.rect(4 * v, 21 * u, 12 * v, 25 * u, "R")                # front thigh
    f.rect(14 * v, 20 * u, 22 * v, 25 * u, "R")               # back thigh
    f.jagged(25 * u, 14 * v, 22 * v, "R", depth=3)
    f.rect(6 * v, 27 * u, 8 * v, 30 * u, "D")                 # blood down the shin
    # Shirt is the strip left on the back, gut dropped forward out of it.
    f.trapezoid(12 * u, 10 * v, 23 * u, 7 * v, "Q", cx=19.5 * v)
    f.jagged(21 * u, 16 * v, 23 * v, "Q", depth=3)
    # Far arm reaching, under the gut, so only its outer half shows.
    f.limb(11 * v, 12 * u, 3 * v, 15 * u, 4.4, "Z")
    f.ellipse(2 * v, 17 * u, 2.8 * v, 2.6 * u, "Z")           # far fist
    f.rect(0 * v, 18 * u, 4 * v, 18 * u, "X")                 # knuckles
    f.ellipse(10 * v, 17 * u, 7.4 * v, 6.2 * u, "Z")          # chest and gut
    f.rect(5 * v, 14 * u, 13 * v, 14 * u, "X")                # ribs
    f.rect(5 * v, 16 * u, 13 * v, 16 * u, "X")
    f.rect(11 * v, 18 * u, 15 * v, 21 * u, "E")               # rot across the flank
    f.rect(6 * v, 19 * u, 9 * v, 21 * u, "D")                 # blood on the belly
    f.rect(4 * v, 12 * u, 8 * v, 12 * u, "D")                 # blood on the chest
    # Near arm: a thin torn sleeve over the gut, bare fist dragging off the end.
    f.limb(13 * v, 15 * u, 6 * v, 22 * u, 3.0, "Q")
    f.ellipse(5 * v, 24 * u, 3.0 * v, 2.8 * u, "Z")           # near fist
    f.rect(3 * v, 25 * u, 7 * v, 25 * u, "X")
    f.rect(4 * v, 23 * u, 6 * v, 24 * u, "D")                 # ... and the blood on it
    # Neck and skull, shoved forward on the hunch.
    f.rect(10 * v, 8 * u, 15 * v, 12 * u, "Z")                # thick neck
    f.ellipse(8 * v, 5.5 * u, 5.6 * v, 5.0 * u, "Z")          # skull
    f.rect(8 * v, 1 * u, 13 * v, 2 * u, "B")                  # hair left on the crown
    f.rect(4 * v, 2 * u, 6 * v, 3 * u, "B")                   # ... and one matted patch
    f.rect(4 * v, 4 * u, 7 * v, 6 * u, "O")                   # sockets
    f.rect(9 * v, 3 * u, 12 * v, 5 * u, "O")
    f.dot(5 * v, 5 * u, rgb("eef2e6"))
    f.dot(10 * v, 4 * u, rgb("cfd8c8"))
    f.rect(4 * v, 7 * u, 9 * v, 10 * u, "u")                  # slack jaw
    f.rect(5 * v, 7 * u, 8 * v, 7.5 * u, "k")                 # upper teeth
    for x in (6, 8):
        f.dot(x * v, 10 * u, rgb("e8e0cc"))                   # lower teeth
    f.dot(5 * v, 11 * u, rgb("6f2a24"))                       # blood under the chin
    dither(f, "Z", "E", step=11, keep=1)                      # sparse mottling only
    return f


# Both hands plus one pixel of outline, inside the shooter's own 20x28 canvas.
# held() re-lays this patch over whatever gun it just drew, so the hand rects
# below have to stay inside it.
SHOOTER_HANDS = (14, 13, 19, 19)


def shooter():
    """Special-forces operator in a ready stance, facing right at the incoming lane.

    At 20x28 the rank has to be read from shapes, not from texture, so four of them
    do the work: a helmet dome with a brim over the eyes and an NVG plate on the
    forehead, a bright band of ballistic glass under that brim, a plate carrier with
    a pouch block on the belly, and digital-camo dither wherever the carrier is not.
    The carrier is the palest mass on the figure and takes the job the old jacket
    did -- an operator dressed as he actually dresses is a dark shape on a dark
    lane. Hands keep their old rows so the gun still lands on the grip and forend.
    """
    w, h = SLOT_PLAYER
    f = Figure(w, h, rgb("141b26"), seed=9)
    u, v = h / 28.0, w / 20.0
    f.limb(9.5 * v, 18 * u, 7.5 * v, 24 * u, 3.0, "C")        # back leg
    f.limb(11.5 * v, 18 * u, 13.5 * v, 23 * u, 3.0, "C")      # front leg
    f.rect(4 * v, 24 * u, 10 * v, 26 * u, "B")                # boots
    f.rect(11 * v, 23 * u, 17 * v, 25 * u, "B")
    f.rect(12 * v, 20 * u, 14 * v, 21 * u, "M")               # knee pad, front leg
    f.trapezoid(11 * u, 10 * v, 19 * u, 7.5 * v, "V", cx=10 * v)
    f.ellipse(10 * v, 15 * u, 4.2 * v, 4.4 * u, "V")          # chest under the carrier
    f.rect(6 * v, 11 * u, 13 * v, 12.5 * u, "V")              # shoulder yoke
    f.rect(11 * v, 17 * u, 14 * v, 19.5 * u, "P")             # magazine pouch, front
    f.rect(5 * v, 12 * u, 6.5 * v, 16.5 * u, "P")             # radio pack at the back
    f.limb(11 * v, 13 * u, 16 * v, 15.2 * u, 2.8, "C")        # rear arm to the grip
    f.limb(10 * v, 15.6 * u, 15.5 * v, 16.6 * u, 2.6, "C")    # support arm to the forend
    hx0, hy0, hx1, hy1 = SHOOTER_HANDS
    f.rect((hx0 + 1) * v, (hy0 + 1) * u, (hx1 - 2) * v, (hy0 + 3) * u, "J")   # rear hand, grip
    f.rect((hx0 + 2) * v, (hy0 + 3) * u, (hx1 - 1) * v, (hy1 - 1) * u, "J")   # front hand, forend
    f.rect(9 * v, 9 * u, 11.5 * v, 11 * u, "M")               # neck wrapped in cloth
    f.ellipse(10.6 * v, 8.8 * u, 3.4 * v, 2.6 * u, "M")       # lower face and balaclava
    f.ellipse(10.4 * v, 5 * u, 4.6 * v, 4.0 * u, "H")         # helmet dome
    f.rect(11 * v, 6 * u, 17 * v, 7 * u, "H")                 # brim past the forehead
    f.rect(13 * v, 3 * u, 15 * v, 5 * u, "S")                 # night-vision mount
    f.dot(14 * v, 3 * u, GLINT)
    f.rect(10 * v, 8 * u, 15 * v, 9 * u, "G")                 # ballistic goggles
    f.dot(14 * v, 8 * u, GLINT)                               # ... with one specular
    f.rect(8 * v, 8 * u, 9 * v, 9 * u, "M")                   # ... held by a strap
    dither(f, "C", "c", step=8, keep=2)                       # digital camo
    return f


def house():
    """Left edge of the battlefield, one storey per lane.

    The old flat art drew the house as a tall bar, so the wall the zombies bite
    was visible on every lane; a small cottage at the bottom would leave the two
    upper lanes with nothing to hit. The canvas is that same tall box, filled.
    """
    full_w, full_h = SLOT_HOUSE
    f = Figure(full_w, full_h, rgb("1d1208"), seed=12)
    eave = 12
    top = SG_SHOP_TOP - full_h                # field row of canvas row 0

    def lane_row(lane):
        return SG_LANE_TOP + lane * SG_LANE_H + SG_LANE_H // 2 - top

    f.rect(1, eave + 1, full_w - 2, full_h - 3, "A")            # adobe wall
    f.trapezoid(0, 7, eave - 2, full_w + 1, "T")                # gabled roof
    f.rect(0, eave - 2, full_w - 1, eave, "T")                  # eave band
    f.rect(1, full_h - 3, full_w - 2, full_h - 1, "B")          # foundation
    for lane in range(SG_LANE_COUNT - 1):
        cy = lane_row(lane)
        f.rect(4, cy - 4, 9, cy + 2, "h")                       # lit windows
        f.rect(17, cy - 4, 22, cy + 2, "h")
        f.rect(4, cy - 5, 22, cy - 5, "d")                      # lintel
        f.rect(2, cy + 12, full_w - 3, cy + 13, "L")            # storey beam
    door = lane_row(SG_LANE_COUNT - 1)
    f.rect(8, door - 9, 18, full_h - 4, "d")                    # door
    f.dot(16, door + 2, rgb("ffe39a"))                          # knob
    f.dot(3, eave + 22, rgb("8a6a45"))                          # wall grime
    f.dot(23, door - 14, rgb("8a6a45"))
    f.dot(12, full_h - 8, rgb("8a6a45"))
    return f


# Overall length in columns, from the rear of the stock to the muzzle tip. The
# shop cell centres whatever it is given and held() anchors the muzzle tip on the
# engine's bullet column, so these numbers also decide how far the stock reaches
# back past the shooter: a rifle at 19 columns ends at his shoulder, and the
# 28-column silhouettes the first pass drew hung a detached plank in the air.
GUN_LENGTH = {
    "pistol": 13,
    "rifle": 21,
    "ak": 20,
    "mg": 23,
    "gatling": 20,
}

# Fixed-tone details: the shading pass only knows whole materials, so a bore, a
# serration or a screw head has to be written as a literal pixel.
BORE = rgb("0a0d13")
CREASE = rgb("242c39")
GLINT = rgb("eaf0fa")
# The highlight tones are set against each material's own ramp, not against white:
# gunmetal runs 94a2b5/555f6f/262c36, so a highlight equal to the ramp top would
# flatten a receiver into one bright block. METAL_HI is the specular line — the only
# near-white on a real gun — METAL_MID repeats the ramp highlight one row down, and
# the shade/lo pair sits under the ramp shadow so the underside reads as turned away
# from the light.
METAL_HI = rgb("eaf1fb")                  # specular row facing the sky
METAL_MID = rgb("94a2b5")                 # the row just under it
METAL_SHADE = rgb("3a4150")               # the row above the underside
METAL_LO = rgb("1a1f27")                  # underside, away from the light
POLY_HI = rgb("666d7a")
POLY_MID = rgb("454a54")
POLY_SHADE = rgb("22252b")
POLY_LO = rgb("0f1115")
BRASS_HI = rgb("fffbe8")
BRASS_MID = rgb("fff0b4")
BRASS_SHADE = rgb("c98c1e")
BRASS_LO = rgb("8a5f12")
WOOD_LIGHT = rgb("c9945f")                # grain streak catching the light
WOOD_DARK = rgb("3a2312")                 # grain groove sunk into the stock


def gun(kind):
    """Side profiles, barrel pointing right at the incoming lane.

    Each one is drawn as the real thing it is named after, at the size where that
    is still legible: a slide and a raked grip for the pistol, a full-length wooden
    stock with a turned-down bolt handle for the rifle, the banana magazine, gas
    tube and canted muzzle brake of the AK, cooling rings with a belt-fed box for
    the machine gun, and a separated barrel cluster on a brass drive hub for the
    gatling. Parts are authored in local columns -- stock at 1, muzzle at the
    length in GUN_LENGTH -- and shifted into the middle of the cell, so one drawing
    serves as the shop icon and as the gun in hand. Ink stays within four rows of
    the barrel line, which is what lets held() drop it between the chin and the
    boots instead of over both.

    Two finishing passes do most of the work at this size. shine() puts a bright
    row on top of a steel part and a dark row under it, which is what separates a
    barrel from a grey bar, and grain() lays a dark line every other row through a
    wooden part. Both only recolor cells that still carry their material id, so they
    cannot bleed into the transparent background and they never overwrite a detail
    already struck with mark().
    """
    w, h = SLOT_SHOP_ICON
    f = Figure(w, h, rgb("0b0e14"), seed=20 + ord(kind[0]))
    axis = 6                              # barrel centre line inside the cell
    length = GUN_LENGTH[kind]
    left = (w - length - 2) // 2          # centre the silhouette and its outline

    def steel(x0, y0, x1, y1):
        f.rect(left + x0, axis + y0, left + x1, axis + y1, "S")

    def wood(x0, y0, x1, y1):
        f.rect(left + x0, axis + y0, left + x1, axis + y1, "W")

    def poly(x0, y0, x1, y1):
        f.rect(left + x0, axis + y0, left + x1, axis + y1, "N")

    def stroke(x0, y0, x1, y1, t, m):
        f.limb(left + x0, axis + y0, left + x1, axis + y1, t, m)

    def blob(cx, cy, rx, ry, m):
        f.ellipse(left + cx, axis + cy, rx, ry, m)

    def mark(x, y, color=CREASE):
        f.dot(left + x, axis + y, color)

    def at(x, y):
        return f.ids[y][x] if 0 <= x < w and 0 <= y < h else " "

    def shine(x0, y0, x1, y1, m="S", hi=METAL_HI, mid=METAL_MID,
              shade=METAL_SHADE, lo=METAL_LO):
        """A gradient across a part's height: bright row facing the sky, softer row
        under it, shade row above a dark underside. A four-row part gets all four
        tones and the ramp keeps the middle of anything taller; a two-row part gets
        bright over dark; a single row only takes the highlight."""
        for x in range(left + x0, left + x1 + 1):
            if y1 == y0:
                if at(x, axis + y0) == m:
                    f.dot(x, axis + y0, hi)
                continue
            if at(x, axis + y0) == m:
                f.dot(x, axis + y0, hi)
            if at(x, axis + y1) == m:
                f.dot(x, axis + y1, lo)
            if y1 - y0 >= 3:
                if at(x, axis + y0 + 1) == m:
                    f.dot(x, axis + y0 + 1, mid)
                if at(x, axis + y1 - 1) == m:
                    f.dot(x, axis + y1 - 1, shade)

    def grain(x0, y0, x1, y1):
        """Grain alternating a light streak and a dark groove: one tone alone
        disappears on whichever end of the ramp it lands."""
        for i, y in enumerate(range(axis + y0 + 1, axis + y1, 2)):
            tone = WOOD_LIGHT if i % 2 == 0 else WOOD_DARK
            for x in range(left + x0, left + x1 + 1):
                if at(x, y) == "W":
                    f.dot(x, y, tone)

    def bore():
        mark(length, 0, BORE)

    if kind == "pistol":
        steel(3, -2, length, 1)                           # slide over the barrel
        shine(3, -2, length, 1)
        poly(3, -4, 5, -3)                                # rear sight
        mark(4, -4, BORE)                                 # ... with its notch
        poly(10, -4, 11, -3)                              # front sight
        mark(10, -4, GLINT)                               # ... and a sight dot
        poly(2, -3, 3, -1)                                # hammer and beavertail
        for x in (4, 5, 6):
            mark(x, 0, BORE)                              # slide serrations
        for x in (8, 9, 10):
            mark(x, -1, BORE)                             # ejection port
            mark(x, 0, GLINT)                             # ... floor catching light
        mark(7, 0, GLINT)                                 # slide-stop pin
        mark(length, -1, GLINT)                           # muzzle crown
        poly(6, 2, 9, 2)                                  # frame above the trigger
        poly(9, 3, 9, 4)                                  # trigger-guard front strap
        poly(7, 4, 9, 4)                                  # trigger-guard bottom
        mark(8, 3, BORE)                                  # trigger
        wood(2, 2, 6, 2)                                  # grip panels, 1911 style
        wood(1, 3, 5, 3)
        wood(1, 4, 4, 4)
        grain(2, 2, 5, 4)
        mark(3, 3, rgb("6b5236"))                         # grip screw
    elif kind == "rifle":
        wood(2, -2, 3, 2)                                 # butt, at the shoulder
        poly(2, -2, 2, 2)                                 # steel buttplate
        shine(2, -2, 2, 2)
        wood(4, -1, 8, 1)                                 # wrist
        wood(3, -3, 6, -3)                                # comb the cheek rests on
        steel(8, -2, 14, 1)                               # receiver
        shine(8, -2, 14, 1)
        steel(10, -3, 12, -3)                             # rear tangent sight
        mark(11, -3, BORE)                                # ... and its notch
        steel(14, -1, length, 0)                          # barrel the length of the gun
        shine(14, -1, length, 0)
        steel(17, -2, 18, 1)                              # front barrel band
        shine(17, -2, 18, 1)
        poly(15, -4, 17, -3)                              # front-sight hood
        poly(15, -2, 15, -2)
        poly(17, -2, 17, -2)
        mark(16, -2, GLINT)                               # the blade inside the hood
        steel(13, 2, 15, 2)                               # bolt body
        shine(13, 2, 15, 2)
        stroke(14, 2, 16, 3, 1.6, "S")                    # turned-down bolt handle
        mark(16, 3, GLINT)                                # bolt knob
        wood(14, 1, 17, 2)                                # lower handguard
        poly(10, 2, 13, 3)                                # floor plate
        poly(12, 4, 14, 4)                                # trigger guard
        mark(11, 3, BORE)                                 # trigger
        grain(2, -2, 8, 2)
        grain(14, 1, 17, 2)
        bore()
    elif kind == "ak":
        wood(2, -2, 3, 2)                                 # butt, at the shoulder
        poly(2, -2, 2, 2)                                 # steel buttplate
        shine(2, -2, 2, 2)
        wood(4, -1, 6, 1)                                 # wrist
        wood(3, -2, 5, -2)                                # comb
        steel(15, -1, 18, 0)                              # barrel
        shine(15, -1, 18, 0)
        steel(6, -2, 12, 1)                               # receiver
        shine(6, -2, 12, 1)
        steel(7, -3, 11, -3)                              # dust cover
        shine(7, -3, 11, -3)
        for x in (8, 9, 10, 11):
            mark(x, -2, CREASE)                           # the seam under its hinge
        steel(12, -3, 16, -2)                             # gas tube above the barrel
        shine(12, -3, 16, -2)
        steel(14, -4, 15, -2)                             # tall front sight block
        shine(14, -4, 15, -2)
        mark(14, -3, BORE)                                # sight post bored in the hood
        wood(13, -1, 16, 1)                               # upper handguard
        steel(17, -2, 17, 1)                              # barrel collar
        shine(17, -2, 17, 1)
        steel(18, -2, length, 1)                          # canted muzzle brake
        shine(18, -2, length, 1)
        mark(19, -1, CREASE)                              # brake slot
        mark(19, 0, CREASE)                             # ... where the light still reaches
        poly(8, 2, 12, 3)                                 # banana magazine, curving out
        poly(10, 4, 13, 4)
        for x in (9, 10, 11):
            mark(x, 3, POLY_HI)                           # rib catching light on the mag
        wood(6, 2, 8, 3)                                  # pistol grip
        wood(5, 4, 7, 4)
        grain(2, -2, 6, 2)
        grain(13, -1, 16, 1)
        grain(6, 2, 8, 4)
        bore()
    elif kind == "mg":
        poly(2, -1, 3, 2)                                 # butt, at the shoulder
        poly(4, 0, 5, 1)                                  # wrist
        steel(5, -2, 14, 2)                               # deep receiver
        shine(5, -2, 14, 2)
        steel(7, -3, 12, -3)                              # top-cover feed way
        shine(7, -3, 12, -3)
        for x in (8, 9, 10, 11, 12):
            mark(x, -2, CREASE)                           # cover seam
        poly(8, -4, 13, -4)                               # carry handle
        poly(8, -3, 8, -3)
        poly(13, -3, 13, -3)
        steel(14, -1, length, 0)                          # heavy barrel
        shine(14, -1, length, 0)
        for x in (16, 18, 20):
            steel(x, -2, x, 1)                            # cooling rings
            shine(x, -2, x, 1)
        steel(22, -2, length, 1)                          # muzzle block
        shine(22, -2, length, 1)
        poly(6, 3, 11, 4)                                 # belt box
        shine(6, 3, 11, 4, m="N", hi=POLY_HI, lo=POLY_LO)
        for x in (7, 9, 11):
            mark(x, 3, rgb("ffd25e"))                     # links feeding in
        poly(12, 3, 14, 4)                                # grip
        stroke(16, 2, 14, 3, 1.6, "S")                     # folded bipod legs
        stroke(16, 2, 18, 3, 1.6, "S")
        mark(14, 3, GLINT)
        mark(18, 3, GLINT)
        bore()
    else:
        for y in (-3, 0, 3):                              # separated barrel cluster
            steel(12, y, 17, y + 1)
            shine(12, y, 17, y + 1)
        steel(14, -4, 15, 4)                              # barrel collar
        shine(14, -4, 15, 4)
        steel(18, -4, length, 4)                          # muzzle plate
        shine(18, -4, length, 4)
        poly(5, -3, 11, 4)                                # drive housing
        shine(5, -3, 11, 4, m="N", hi=POLY_HI, mid=POLY_MID,
              shade=POLY_SHADE, lo=POLY_LO)
        blob(10, 0, 2.2, 3.0, "Y")                        # brass drive hub
        shine(9, -2, 11, 2, m="Y", hi=BRASS_HI, mid=BRASS_MID,
              shade=BRASS_SHADE, lo=BRASS_LO)
        poly(4, -4, 9, -4)                                # carry handle
        poly(4, -3, 4, -3)
        poly(9, -3, 9, -3)
        wood(1, 0, 3, 2)                                  # sparring grip
        wood(3, 1, 4, 1)
        poly(5, 3, 7, 4)                                  # control handle
        for y in (-3, 0, 3):
            mark(length, y, BORE)                         # three bores in the plate
            mark(length - 1, y, GLINT)                    # ... each rimmed in bright
        mark(10, 0, BORE)                                 # hub nut
    return f


def bullet():
    w, h = SLOT_BULLET
    f = Figure(w, h, rgb("000000", 0), seed=31)
    f.ellipse(w - 2, (h - 1) / 2.0, 1.6, 1.0, "Y")
    f.dot(w - 1, h // 2, rgb("fffdf2"))
    f.dot(3, h // 2, rgb("ffe58a", 170))               # tracer tail
    f.dot(1, h // 2, rgb("ffe58a", 90))
    return f


def muzzle_flash():
    w, h = SLOT_FX
    f = Figure(w, h, rgb("000000", 0), seed=33,
               materials={"P": (rgb("fffdf2"), rgb("ffe07a"), rgb("ff8a2e"))})
    cy = (h - 1) / 2.0
    cx = 8                                   # the barrel tip anchors the fireball
    for r in (7.2, 5.0, 3.0):
        f.ellipse(cx, cy, r, r * 0.8, "P")
    f.rect(cx, cy - 1, cx + 14, cy + 1, "P")             # directional spike
    f.limb(cx, cy, cx + 10, cy - 5, 2.0, "P")
    f.limb(cx, cy, cx + 10, cy + 5, 2.0, "P")
    f.dot(cx + 2, cy, rgb("fffdf2"))
    f.dot(cx + 6, cy, rgb("fffdf2"))
    return f


def star_burst(seed, material, rays, core, hollow):
    w, h = SLOT_FX
    f = Figure(w, h, rgb("000000", 0), seed=seed, materials={"P": material})
    cx, cy = (w - 1) / 2.0, (h - 1) / 2.0
    for index, (ang, length) in enumerate(rays):
        rad = math.radians(ang)
        inner = core * 0.6
        f.limb(cx + inner * math.cos(rad), cy + inner * math.sin(rad),
               cx + length * math.cos(rad), cy + length * math.sin(rad),
               1.6 if index % 2 else 2.4, "P")
    f.ellipse(cx, cy, core, core, "P")
    if hollow:
        f.clear(cx - hollow, cy - hollow, cx + hollow, cy + hollow)
    else:
        f.dot(cx, cy, rgb("fffdf2"))
    return f


def hit_spark():
    return star_burst(35, (rgb("fffdf2"), rgb("ffe9a8"), rgb("ffb44a")),
                      ((0, 9), (40, 5), (90, 9), (130, 5), (180, 9), (220, 5),
                       (270, 9), (320, 5)), 2.8, 0)


def ouch():
    return star_burst(39, (rgb("ff8a7a"), rgb("ff6a58"), rgb("c8382e")),
                      ((0, 11), (45, 6), (90, 11), (135, 6), (180, 11), (225, 6),
                       (270, 11), (315, 6)), 3.6, 2)


def death_puff():
    """Rot breaking apart and rising, so it never reads as a pile on the ground."""
    w, h = SLOT_FX
    f = Figure(w, h, rgb("000000", 0), seed=37,
               materials={"P": (rgb("a3ad9c", 205), rgb("6f7a6c", 160),
                                rgb("464f48", 115))})
    base = h - 7
    for cx, r in ((5, 3.2), (11, 4.0), (17, 3.4), (21, 2.4)):
        f.ellipse(cx, base, r, r * 0.7, "P")
    for cx, cy, r in ((8, base - 6, 2.6), (15, base - 9, 2.2), (20, base - 4, 1.8)):
        f.ellipse(cx, cy, r, r, "P")
    f.dot(6, 2, rgb("7f8b7a", 150))                    # rising bits
    f.dot(13, 1, rgb("7f8b7a", 105))
    return f


def barrel():
    """Rolling hazard: a steel drum seen face-on as it comes down the lane.

    At 20x20 two things have to read at once -- that it is metal, and that it is
    *turning*. A circle that is symmetric in both axes is a wheel at rest, and the
    app only ever has one frame per object, so the spin is carried by structure: a
    dark lid sunk inside a bright rim, one stave line, a brass hub nut, and three
    bolts that deliberately sit off-axis. Weathering is three rust specks rather
    than a dither pass -- mottling the whole shell turns the drum back into the
    grey disc it was drawn over, and a disc is exactly the thing that cannot look
    like it is moving.
    """
    w, h = SLOT_HAZARD
    f = Figure(w, h, rgb("15100a"), seed=51,
               materials={"S": (rgb("9dabb9"), rgb("606a79"), rgb("2d333d")),   # rim and hoop
                          "N": (rgb("5a6270"), rgb("383e49"), rgb("1d2128"))})  # recessed lid
    cx, cy = (w - 1) / 2.0, (h - 1) / 2.0

    def ring(r, material):
        for deg in range(0, 360, 2):
            rad = math.radians(deg)
            f.put(int(round(cx + r * math.cos(rad))),
                  int(round(cy + r * math.sin(rad))), material)

    f.ellipse(cx, cy, 9.0, 9.0, "S")
    f.ellipse(cx, cy, 6.6, 6.6, "N")                      # recessed lid
    ring(6.9, "S")                                        # hoop bounding it
    f.limb(cx - 4.8, cy - 4.2, cx - 4.8, cy + 4.2, 0.9, "S")   # stave line: the spin
    f.ellipse(cx, cy, 1.6, 1.6, "Y")                      # hub nut
    for deg in (30, 150, 270):                            # three off-axis bolts
        rad = math.radians(deg)
        f.dot(cx + 4.4 * math.cos(rad), cy + 4.4 * math.sin(rad), rgb("dde4ec"))
    for deg in (205, 225, 245):                           # light from the upper left
        rad = math.radians(deg)
        f.dot(cx + 7.6 * math.cos(rad), cy + 7.6 * math.sin(rad), rgb("e6edf5", 200))
    for x, y in ((13, 14), (15, 12), (14, 16)):           # rust where the rim is dented
        f.dot(x, y, rgb("8a5238", 220))
    for y, a in ((4, 150), (14, 150)):                    # motion streaks behind it
        f.dot(w - 1, y, rgb("ffe58a", a))
    return f


def card(kind):
    """A dropped power-up card: coloured paper, a dark inner rule, one emblem.

    The emblem has to carry the meaning on its own -- 力/滚/筒 are not in the font
    subset, and a card that spells a word the panel cannot draw shows a blank box.
    A flame means "your gun hits harder", a cross means "you get a heart back", and
    each is drawn as its own material so the shading pass gives it relief against
    the paper instead of a flat sticker.
    """
    w, h = SLOT_CARD
    face, outline, seed = {
        "fire": ((rgb("e2604a"), rgb("a8382a"), rgb("651c16")), rgb("2b1008"), 53),
        "heal": ((rgb("72c069"), rgb("3f8046"), rgb("234a2c")), rgb("0d1c10"), 57),
    }[kind]
    f = Figure(w, h, outline, seed=seed, materials={"P": face})
    cx = (w - 1) / 2.0
    f.rect(1, 1, w - 2, h - 2, "P")
    f.rect(3, 3, w - 4, h - 4, "B")                        # inner rule, one pixel
    f.rect(4, 4, w - 5, h - 5, "P")                        # ... back to paper inside it
    if kind == "fire":
        f.ellipse(cx, 10.5, 2.2, 2.8, "Y")                # flame body
        f.limb(cx + 0.3, 9.0, cx + 1.3, 5.5, 1.6, "Y")    # ... licking up and right
        f.dot(cx, 11, rgb("fffdf2"))                      # hot core
        f.dot(cx - 1, 9, rgb("fffdf2"))
        f.dot(cx + 3, 4, rgb("ffd25e", 190))              # one spark, off the tip
    else:
        f.rect(cx - 1, 5, cx + 1, 12, "k")                # cross: upright
        f.rect(cx - 2, 7, cx + 2, 9, "k")                 # ... and arm
        f.dot(cx - 1, 6, rgb("f0f4fa"))                   # lit from the upper left
    return f


def held(kind):
    """Shooter plus one gun, anchored so the barrel tip lands on HELD_MUZZLE_X.

    The gun has to be blitted over the body to hide the muzzle behind the barrel,
    which would also hide the hands; the hands therefore go back on top, patch and
    outline together, so every weapon reads as gripped rather than floating.
    """
    fig = Figure(SLOT_HELD[0], SLOT_HELD[1], rgb("1b2739"), seed=41)
    body = shooter()
    body.blit_onto(fig, HELD_BODY_X, 0)
    weapon = gun(kind)
    x0, y0, x1, y1 = weapon.ink_box()
    ox, oy = HELD_MUZZLE_X - x1, int(round(HELD_HAND_Y - (y0 + y1) / 2.0))
    if x0 + ox < 0 or x1 + ox >= SLOT_HELD[0] or y0 + oy < 0 or y1 + oy >= SLOT_HELD[1]:
        raise SystemExit(f"held {kind}: gun ink {x0}..{x1} x {y0}..{y1} will not fit "
                         f"the {SLOT_HELD[0]}x{SLOT_HELD[1]} canvas")
    weapon.blit_onto(fig, ox, oy)
    grid = body.grid()
    hx0, hy0, hx1, hy1 = SHOOTER_HANDS
    for y in range(int(hy0), int(hy1) + 1):
        for x in range(int(hx0), int(hx1) + 1):
            if 0 <= y < SLOT_PLAYER[1] and grid[y][x] is not None:
                fig.paste(HELD_BODY_X + x, y, grid[y][x])
    return fig


WEAPON_KINDS = (("pistol", "手枪"), ("rifle", "步枪"), ("ak", "AK-47"),
                ("mg", "机枪"), ("gatling", "加特林"))


# --------------------------------------------------------------------------- registry

def build_sprites():
    """[(ident, comment, Figure, pose)] in the order the C file declares them.

    The shooter only ever appears holding a gun, so there is no standalone body
    frame: the app's player image is one of the spr_player_* composites below.
    """
    zomb, gnt = zombie(), giant()
    out = [
        ("spr_zombie", "普通僵尸行走帧(面向左)。", zomb, "walk"),
        ("spr_zombie_hit", "普通僵尸中弹提亮帧。", zomb, "hit"),
        ("spr_giant", "巨人僵尸行走帧(面向左)。", gnt, "walk"),
        ("spr_giant_hit", "巨人僵尸中弹提亮帧。", gnt, "hit"),
        ("spr_house", "老家(贴战场左边缘,底部对齐)。", house(), "walk"),
        ("spr_bullet", "子弹拖尾。", bullet(), "walk"),
        ("spr_muzzle", "枪口火光(火球中心列见 SG_SPR_MUZZLE_FLASH_X)。",
         muzzle_flash(), "walk"),
        ("spr_spark", "命中火星。", hit_spark(), "walk"),
        ("spr_death", "僵尸死亡尘团。", death_puff(), "walk"),
        ("spr_ouch", "老家被啃的疼号。", ouch(), "walk"),
        ("spr_barrel", "滚筒:横躺的铁桶正面,只有换车道能躲。", barrel(), "walk"),
        ("spr_card_fire", "火力卡:火苗图案,不含任何字形。", card("fire"), "walk"),
        ("spr_card_heal", "回血卡:十字图案。", card("heal"), "walk"),
    ]
    for kind, label in WEAPON_KINDS:
        out.append((f"spr_wpn_{kind}", f"{label}商店图标(枪口朝右)。", gun(kind), "walk"))
    for kind, label in WEAPON_KINDS:
        out.append((f"spr_player_{kind}",
                    f"射手手持{label}({SLOT_HELD[0]}x{SLOT_HELD[1]} 画布,"
                    f"身体从第 {HELD_BODY_X} 列起)。",
                    held(kind), "walk"))
    return out


# --------------------------------------------------------------------------- C output

def packed(color):
    r, g, b, a = color
    if a not in (0, 255):
        r, g, b = r * a // 255, g * a // 255, b * a // 255
    return struct.pack("<BBBB", b, g, r, a)


def emit_sprite(out, ident, comment, figure, pose):
    grid = figure.grid(pose)
    opaque = sum(1 for row in grid for color in row if color is not None)
    out.append(f"/* {comment} {figure.w}x{figure.h}, {opaque} 个可见像素 */")
    out.append(f"static const LV_ATTRIBUTE_MEM_ALIGN uint8_t {ident}_map[] = {{")
    for row in grid:
        line = "    "
        for color in row:
            piece = "".join(f"0x{byte:02x}, " for byte in packed(color or (0, 0, 0, 0)))
            if len(line) + len(piece) > 100:
                out.append(line.rstrip())
                line = "    "
            line += piece
        out.append(line.rstrip())
    out.append("};")
    out.extend([
        f"const lv_image_dsc_t {ident} = {{",
        "    .header =",
        "        {",
        "            .magic = LV_IMAGE_HEADER_MAGIC,",
        "            .cf = LV_COLOR_FORMAT_ARGB8888,",
        "            .flags = LV_IMAGE_FLAGS_PREMULTIPLIED,",
        f"            .w = {figure.w},",
        f"            .h = {figure.h},",
        f"            .stride = {figure.w * 4},",
        "        },",
        f"    .data_size = {figure.w * figure.h * 4},",
        f"    .data = {ident}_map,",
        "};",
        "",
    ])
    return opaque


BANNER = [
    "/* 由 tools/gen_shooter_sprites.py 生成 —— 不要手改。 */",
    "/* Generated by tools/gen_shooter_sprites.py: multi-tone pixel-art sprites for the",
    " * shooter battlefield. ARGB8888 pixel data is stored premultiplied. */",
    "",
    "#ifndef SHOOTER_SPRITES_H",
    "#define SHOOTER_SPRITES_H",
    "",
    # LVGL 的 image2c 会按 LV_LVGL_H_INCLUDE_SIMPLE 分两种写法,但本仓库的源码
    # 一律用简单名(managed_components/lvgl__lvgl 直接在搜索路径上)。
    '#include "lvgl.h"',
    "",
]

# The pixel canvases carry no position of their own; these are the columns the
# app has to offset them by so the barrel tip and the fireball land on the
# engine's bullet spawn point instead of somewhere inside the shooter.
ANCHORS = [
    "/* 贴图对齐列:画布左边缘要往负方向挪这么多像素。 */",
    f"#define SG_SPR_HELD_BODY_X    {HELD_BODY_X}   /* 持枪画布内身体起始列,"
    f"图片放在 SG_PLAYER_X - {HELD_BODY_X} */",
    f"#define SG_SPR_MUZZLE_FLASH_X {MUZZLE_FLASH_X}   /* 火光画布内火球中心列,"
    f"图片放在 SG_PLAYER_X + SG_PLAYER_W - {MUZZLE_FLASH_X} */",
    f"#define SG_SPR_FX_HALF        {SLOT_FX[0] // 2}   /* 火光之外的特效都是 {SLOT_FX[0]}x{SLOT_FX[1]}"
    f" 居中画布,图片放在锚点 - {SLOT_FX[0] // 2} */",
    f"#define SG_SPR_SHOP_ICON_H    {SLOT_SHOP_ICON[1]}   /* 商店格图标行高,"
    f"武器名要排在它下面 */",
    "",
]


def write_sources(sprites):
    os.makedirs(IMAGE_DIR, exist_ok=True)
    body = ['#include "shooter_sprites.h"', ""]
    for ident, comment, figure, pose in sprites:
        emit_sprite(body, ident, comment, figure, pose)
    src_path = os.path.join(IMAGE_DIR, "shooter_sprites.c")
    with open(src_path, "w", encoding="utf-8") as f:
        f.write("\n".join(body))

    decl = list(BANNER)
    decl.extend(ANCHORS)
    for ident, comment, figure, pose in sprites:
        decl.append(f"/* {comment} {figure.w}x{figure.h} */")
        decl.append(f"extern const lv_image_dsc_t {ident};")
    decl.append("")
    decl.append("#endif /* SHOOTER_SPRITES_H */")
    decl.append("")
    hdr_path = os.path.join(IMAGE_DIR, "shooter_sprites.h")
    with open(hdr_path, "w", encoding="utf-8") as f:
        f.write("\n".join(decl))
    return src_path, hdr_path


# --------------------------------------------------------------------------- preview

def _chunk(tag, payload):
    return (struct.pack(">I", len(payload)) + tag + payload
            + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF))


def png_write(path, width, height, rgba_bytes):
    raw = bytearray()
    for y in range(height):
        raw.append(0)
        raw.extend(rgba_bytes[y * width * 4:(y + 1) * width * 4])
    data = (b"\x89PNG\r\n\x1a\n"
            + _chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + _chunk(b"IDAT", zlib.compress(bytes(raw), 9))
            + _chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(data)


class Sheet:
    """Integer-scaled RGBA canvas with a chequerboard and a whole-pixel blitter."""

    def __init__(self, width, height, scale, bg=BG_FIELD, chequer=12):
        self.w, self.h, self.s = width, height, scale
        self.paper = bytearray()
        for y in range(height * scale):
            for x in range(width * scale):
                light = ((x // (chequer * scale)) + (y // (chequer * scale))) % 2 == 0
                base = bg[:3] if light else tuple(min(255, v + 14) for v in bg[:3])
                self.paper += bytes(base + (255,))

    def blend(self, px, py, color):
        r, g, b, a = color
        off = (py * self.w * self.s + px) * 4
        if a >= 255:
            self.paper[off:off + 4] = bytes((r, g, b, 255))
            return
        t = a / 255.0
        self.paper[off:off + 4] = bytes((
            int(r * t + self.paper[off] * (1 - t)),
            int(g * t + self.paper[off + 1] * (1 - t)),
            int(b * t + self.paper[off + 2] * (1 - t)), 255))

    def fill(self, x0, y0, x1, y1, color):
        for y in range(max(int(y0), 0), min(int(y1), self.h)):
            for x in range(max(int(x0), 0), min(int(x1), self.w)):
                for dy in range(self.s):
                    for dx in range(self.s):
                        self.blend(x * self.s + dx, y * self.s + dy, color)

    def blit(self, grid, ox, oy, outline=None):
        for y, row in enumerate(grid):
            for x, color in enumerate(row):
                if color is None:
                    continue
                for dy in range(self.s):
                    for dx in range(self.s):
                        px, py = (ox + x) * self.s + dx, (oy + y) * self.s + dy
                        if 0 <= px < self.w * self.s and 0 <= py < self.h * self.s:
                            self.blend(px, py, color)
        if outline and grid:
            w, h = len(grid[0]), len(grid)
            self.fill(ox, oy, ox + w, oy + 1, outline)
            self.fill(ox, oy + h - 1, ox + w, oy + h, outline)
            self.fill(ox, oy, ox + 1, oy + h, outline)
            self.fill(ox + w - 1, oy, ox + w, oy + h, outline)

    def save(self, path):
        png_write(path, self.w * self.s, self.h * self.s, bytes(self.paper))
        return self.w * self.s, self.h * self.s


def render_sheet(sprites, path):
    """Every figure inside its engine draw box, the yellow rule marking that box."""
    cols = 4
    cell = 44
    tall = max(figure.h for _i, _c, figure, _p in sprites)
    grid_sprites = [s for s in sprites if s[2].h <= cell]
    rows = (len(grid_sprites) + cols - 1) // cols
    sheet = Sheet(cols * cell, rows * cell + tall + 4, PREVIEW_SHEET_SCALE)
    for idx, (ident, _c, figure, pose) in enumerate(grid_sprites):
        cx, cy = (idx % cols) * cell, (idx // cols) * cell
        sheet.blit(figure.grid(pose), cx + max(1, (cell - figure.w) // 2),
                   cy + max(1, (cell - figure.h) // 2), EDGE_SHEET)
    band = 0
    for _idx, (_ident, _c, figure, pose) in enumerate(sprites):
        if figure.h > cell:
            sheet.blit(figure.grid(pose), 2 + band * cell, rows * cell + 2, EDGE_SHEET)
            band += 1
    return sheet.save(path)


def render_mock(sprites, path):
    """The real 320x240 layout so relative scale is judged where it plays."""
    grids = {ident: figure.grid(pose) for ident, _c, figure, pose in sprites}
    field = Sheet(SG_FIELD_W, SG_FIELD_H, PREVIEW_MOCK_SCALE, bg=BG_FIELD, chequer=40)
    field.fill(0, 0, SG_FIELD_W, SG_HUD_H, BG_HUD)
    field.fill(0, SG_SHOP_TOP, SG_FIELD_W, SG_FIELD_H, BG_SHOP)
    for lane in range(SG_LANE_COUNT):
        y = SG_LANE_TOP + lane * SG_LANE_H
        if lane % 2:
            field.fill(0, y, SG_FIELD_W, y + SG_LANE_H, BG_FIELD_ALT)
        field.fill(0, y, SG_FIELD_W, y + 1, EDGE_LANE)
    field.fill(0, SG_LANE_TOP + SG_LANE_COUNT * SG_LANE_H, SG_FIELD_W, SG_SHOP_TOP,
               EDGE_LANE)

    def lane_bottom(lane):
        return SG_LANE_TOP + (lane + 1) * SG_LANE_H

    field.blit(grids["spr_house"], SG_HOUSE_X, SG_SHOP_TOP - len(grids["spr_house"]))
    held = grids["spr_player_ak"]
    held_top = lane_bottom(1) - SG_LANE_H // 2 - len(held) // 2
    field.blit(held, HELD_ORIGIN_X, held_top)
    barrel_y = held_top + HELD_HAND_Y
    for kind, lane, zx in (("spr_zombie", 0, 236), ("spr_zombie_hit", 1, 258),
                           ("spr_giant", 2, 288)):
        grid = grids[kind]
        field.blit(grid, zx, lane_bottom(lane) - 5 - len(grid))
    for i in range(4):
        field.blit(grids["spr_bullet"], SG_MUZZLE_X + 18 + i * 26,
                   barrel_y - len(grids["spr_bullet"]) // 2)
    field.blit(grids["spr_muzzle"], SG_MUZZLE_X - MUZZLE_FLASH_X,
               barrel_y - len(grids["spr_muzzle"]) // 2)
    field.blit(grids["spr_spark"], 198, SG_LANE_TOP + 16)
    field.blit(grids["spr_death"], 150, lane_bottom(2) - 24)
    field.blit(grids["spr_ouch"], SG_HOUSE_X + 2, SG_LANE_TOP + 30)
    # 滚筒贴着道面滚过来,卡片在车道中间漂着:两者都不能让人误读成"又一波僵尸"。
    barrel_grid = grids["spr_barrel"]
    field.blit(barrel_grid, 172, lane_bottom(2) - 5 - len(barrel_grid))
    for i, ident in enumerate(("spr_card_fire", "spr_card_heal")):
        grid = grids[ident]
        mid = SG_LANE_TOP + SG_LANE_H // 2 - len(grid) // 2
        field.blit(grid, 108 + i * 22, mid)

    cell_w = 56
    for i, (kind, _label) in enumerate(WEAPON_KINDS):
        x = 8 + i * (cell_w + 4)
        field.fill(x, SG_SHOP_TOP + 4, x + cell_w, SG_SHOP_TOP + 36, BG_CELL)
        grid = grids[f"spr_wpn_{kind}"]
        field.blit(grid, x + (cell_w - len(grid[0])) // 2, SG_SHOP_TOP + 8)
    return field.save(path)


# --------------------------------------------------------------------------- main

def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--preview-only", action="store_true",
                    help="regenerate only the preview PNGs")
    args = ap.parse_args()

    sprites = build_sprites()

    if not args.preview_only:
        src, hdr = write_sources(sprites)
        total = sum(f.w * f.h * 4 for _i, _c, f, _p in sprites)
        print(f"{os.path.relpath(src, REPO_ROOT)} + {os.path.relpath(hdr, REPO_ROOT)}: "
              f"{len(sprites)} images, {total} bytes of pixel data")
        for ident, _comment, figure, pose in sprites:
            opaque = sum(1 for row in figure.grid(pose) for v in row if v is not None)
            print(f"  {ident:<22} {figure.w:>3}x{figure.h:<3} {opaque:>5} px "
                  f"{figure.w * figure.h * 4:>6} B")

    sheet = os.path.join(IMAGE_DIR, "shooter_sprites_preview.png")
    print("wrote %s %s" % (os.path.relpath(sheet, REPO_ROOT),
                           render_sheet(sprites, sheet)))
    mock = os.path.join(IMAGE_DIR, "shooter_battlefield_preview.png")
    print("wrote %s %s" % (os.path.relpath(mock, REPO_ROOT),
                           render_mock(sprites, mock)))


if __name__ == "__main__":
    main()
