#!/usr/bin/env python3
"""Build the one-page wiring sheets: docs/wiring/*.pdf (to print or share) and
*.png (shown inline on GitHub). Run it with `make wiring-sheets`.

One sheet per way of wiring the paddle. The words and the drawings all live in
this file; both outputs are committed, so re-run it and commit them together
whenever a pin, a part or a step changes. docs/WIRING.md holds the background.

Needs Pillow and a Chrome or Chromium (set CHROME= if it is not found).
The page is US Letter with margins wide enough to print on A4 as well.
"""
import base64
import glob
import io
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "docs" / "wiring"
PHOTOS = ROOT / "docs" / "img" / "wiring"

RED, BLACK, WHITE = "#D63230", "#1c1c1c", "#ffffff"
BLUE, GREEN, YELLOW = "#2460C8", "#1E8A4C", "#F2B705"
COPPER = "#B5532A"


# --- SVG helpers -------------------------------------------------------------

def text(x, y, s, size=13, weight=400, fill="#1c1c1c", anchor="start"):
    return (f'<text x="{x}" y="{y}" font-size="{size}" font-weight="{weight}" '
            f'fill="{fill}" text-anchor="{anchor}">{s}</text>')


def rect(x, y, w, h, fill="#fff", stroke="none", sw=1.5, r=6, extra=""):
    return (f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{r}" '
            f'fill="{fill}" stroke="{stroke}" stroke-width="{sw}" {extra}/>')


def wire(points, color, w=5):
    """A wire: white halo (so crossings read as crossings), dark edge, colour."""
    d = " ".join(f"{x},{y}" for x, y in points)
    base = f'<polyline points="{d}" fill="none" stroke-linejoin="round" '
    return (base + f'stroke="#fff" stroke-width="{w + 6}"/>'
            + base + f'stroke="#444" stroke-width="{w + 2}" stroke-linecap="round"/>'
            + base + f'stroke="{color}" stroke-width="{w}" stroke-linecap="round"/>')


def badge(x, y, letter):
    return (f'<circle cx="{x}" cy="{y}" r="13" fill="#1c1c1c"/>'
            + text(x, y + 5.5, letter, 16, 700, "#fff", "middle"))


def screw(x, y, r=8):
    return (f'<circle cx="{x}" cy="{y}" r="{r}" fill="#e8efe9" stroke="#1E5C34" stroke-width="2"/>'
            f'<line x1="{x - r + 3}" y1="{y}" x2="{x + r - 3}" y2="{y}" stroke="#1E5C34" stroke-width="2"/>')


def cross(x, y, r=7, color="#D63230"):
    return (f'<path d="M{x - r} {y - r}L{x + r} {y + r}M{x + r} {y - r}L{x - r} {y + r}" '
            f'stroke="{color}" stroke-width="4" stroke-linecap="round"/>')


# --- The machine end, the same on every sheet --------------------------------

# letter, Apollo-side plug, machine wire colour and name
ENDS = [("A", "F", WHITE, "thin WHITE"), ("B", "M", BLACK, "thin BLACK"),
        ("C", "F", BLACK, "thick BLACK"), ("D", "M", WHITE, "thick WHITE")]


def machine_end(x, ys, colors, right=744, name_dx=200):
    """Four plug pairs from x to `right`. `colors` = Apollo-side wire colours."""
    s = ""
    for title, sub, y0, y1 in (("TO THE MICRA", "thin wires", ys[0], ys[1]),
                               ("TO THE PADDLE", "thick wires", ys[2], ys[3])):
        s += rect(x + 118, y0 - 26, right - x - 119, y1 - y0 + 52, "#FBF1EB", COPPER, 1.5, 8)
        mid = (y0 + y1) / 2
        s += text(right - 12, mid - 2, title, 12, 700, COPPER, "end")
        s += text(right - 12, mid + 13, sub, 11.5, 400, COPPER, "end")
    for (letter, sex, mcol, mname), y, col in zip(ENDS, ys, colors):
        thick = 9 if letter in "CD" else 4
        s += wire([(x - 14, y), (x + 14, y)], col)
        # Apollo's plug, pink like the photos; the machine's own is red
        s += rect(x + 10, y - 9, 44, 18, "#F3A6BC", "#A34D68", 1.5, 5)
        s += wire([(x + 150, y), (x + name_dx - 10, y)], mcol, thick)
        s += rect(x + 106, y - 9, 48, 18, "#C62828", "#7d1616", 1.5, 5)
        if sex == "M":
            s += rect(x + 54, y - 3.5, 22, 7, "#cfd3d6", "#555", 1.2, 3)
        else:
            s += rect(x + 84, y - 3.5, 22, 7, "#cfd3d6", "#555", 1.2, 3)
        s += text(x + 32, y + 4, "male" if sex == "M" else "female", 10.5, 700, "#5a1c30", "middle")
        s += badge(x + 80, y - 20, letter)
        s += text(x + name_dx, y + 4.5, mname, 12.5, 700)
    return s


# --- Drawings ----------------------------------------------------------------

def svg(h, body, w=744):
    return f'<svg viewBox="0 0 {w} {h}" width="{w}" height="{h}">{body}</svg>'


SIDE_W = 556  # a drawing that sits beside the checklist


def draw_s3():
    ys = [48, 126, 214, 292]
    s = rect(2, 14, 176, 320, "#22324a", r=12)
    s += text(16, 40, "Apollo 4.3C", 16, 700, "#fff")
    s += text(16, 57, "screw terminals", 12, 400, "#cdd6e4")
    for name, y in (("DO0", 88), ("GND", 170), ("DI0", 252)):
        s += rect(108, y - 18, 70, 36, "#2E8B57", "#1E5C34", 2, 4) + screw(162, y)
        s += text(132, y + 5, name, 14, 700, "#fff", "middle")
    s += rect(108, 290, 70, 30, "#6d7a86", "#4b5560", 2, 4)
    s += text(143, 309, "DI COM", 12, 700, "#fff", "middle")
    s += cross(192, 305) + text(206, 310, "leave empty", 12, 700, RED)
    s += wire([(178, 88), (330, 88), (366, 48), (400, 48)], RED)
    s += wire([(178, 170), (330, 170), (366, 126), (400, 126)], BLACK)
    s += wire([(330, 170), (366, 214), (400, 214)], BLACK)
    s += '<circle cx="330" cy="170" r="7" fill="#1c1c1c"/>'
    s += wire([(178, 252), (330, 252), (366, 292), (400, 292)], WHITE)
    for name, y in (("RED", 88), ("BLACK", 170), ("WHITE", 252)):
        s += text(254, y - 9, name, 12.5, 700, anchor="middle")
    s += text(254, 188, "one wire, two plugs", 11.5, 400, "#444", "middle")
    s += machine_end(410, ys, [RED, BLACK, BLACK, WHITE])
    return svg(340, s)


def header_rows(x, y, pitch, top, bottom, used):
    """The P4 header, labels upright: two label rows above two hole rows.
    `used` maps (row, column) -> colour."""
    n = len(top)
    s = rect(x - pitch / 2, y - 48, pitch * n, 40, "#1F4E8C", r=3)
    s += rect(x - pitch / 2, y, pitch * n, 56, "#2b2b2b", r=3)
    for i in range(n):
        for row, label in ((0, top[i]), (1, bottom[i])):
            hit = (row, i) in used
            cy = y + 15 + row * 26
            s += text(x + i * pitch, y - 32 + row * 18, label, 12.5 if hit else 11,
                      700 if hit else 400, "#FFE14D" if hit else "#b9cbe2", "middle")
            s += rect(x + i * pitch - 7, cy - 7, 14, 14,
                      used.get((row, i), "#0b0b0b"), "#FFE14D" if hit else "#666", 2.5 if hit else 1, 2)
    return s


def header_cols(x, y, pitch, edge, inner, used):
    """The X boards' header as their back shows it: vertical, on the left, board
    edge to the left, both label columns to its right. Electrically it is the
    5 inch header turned a quarter turn. `used` maps (column, row) -> colour,
    column 0 = board edge."""
    n = len(edge)
    s = rect(x, y - pitch / 2, 56, pitch * n, "#2b2b2b", r=3)
    s += rect(x + 60, y - pitch / 2, 92, pitch * n, "#1F4E8C", r=3)
    for i in range(n):
        for col, label in ((0, edge[i]), (1, inner[i])):
            hit = (col, i) in used
            cx, cy = x + 15 + col * 26, y + i * pitch
            s += text(x + 83 + col * 44, cy + 4, label, 12 if hit else 11, 700 if hit else 400,
                      "#FFE14D" if hit else "#b9cbe2", "middle")
            s += rect(cx - 7, cy - 7, 14, 14, used.get((col, i), "#0b0b0b"),
                      "#FFE14D" if hit else "#666", 2.5 if hit else 1, 2)
    s += (f'<line x1="{x - 12}" y1="{y - pitch / 2}" x2="{x - 12}" y2="{y + pitch * (n - 0.5)}" '
          'stroke="#999" stroke-width="1.5" stroke-dasharray="5 4"/>')
    return s


def x_back(rows):
    """The whole back of an X board, small: USB connectors on the left, header
    beside them. `rows` = (first, last) header pair to highlight, of 20."""
    s = rect(14, 46, 92, 158, "#1F4E8C", "#12325c", 1.5, 6)
    s += rect(14, 46, 17, 158, "#2a62a8", "#12325c", 1.5, 4)
    for y in (148, 172):
        s += rect(7, y, 17, 14, "#cfd3d6", "#555", 1.2, 3)
    s += text(3, 218, "USB connectors", 11, 700)
    top, step = 62, 4.6
    s += rect(36, top, 13, step * 20, "#1c1c1c", r=1)
    s += rect(62, 112, 32, 32, "#cfd3d6", "#555", 1, 2)
    a, b = rows
    s += rect(33.5, top + a * step - 2, 18, (b - a + 1) * step + 4, "none", "#FFE14D", 3, 3)
    return s


def draw_p4_block_x():
    s = text(0, 14, "Where the block plugs in", 14, 700)
    s += text(0, 31, "Back of the board, USB connectors on the left.", 12, 700, GREEN)
    s += x_back((0, 2))
    s += '<path d="M54 64L140 48M54 76L140 124" stroke="#c9a800" stroke-width="1.5" stroke-dasharray="4 3"/>'
    s += header_cols(148, 62, 25, ["IO48", "IO47", "IO46", "GND", "IO32", "GND"],
                     ["GND", "IO52", "IO51", "IO50", "IO49", "IO35"],
                     {(1, 0): BLACK, (1, 1): RED, (1, 2): WHITE})
    s += rect(175, 48, 28, 79, "none", "#FFE14D", 3.5, 5)
    s += text(134, 218, "Holes NEAREST the labels", 12, 700, GREEN)
    # the block, turned the way it plugs in: slot 1 on top, wires to the right
    bx, slot = 352, [68 + i * 41 for i in range(4)]
    out, leg = bx + 46, bx + 74
    s += text(312, 14, "What goes in each slot", 14, 700)
    s += text(312, 31, "Slot 1 on top, wires to the right.", 12, 700, GREEN)
    s += rect(bx, 46, 46, 168, "#2E8B57", "#1E5C34", 2, 4)
    for i, (y, name) in enumerate(zip(slot, ("GND", "IO52", "IO51", None))):
        s += screw(bx + 30, y, 9) + text(bx + 11, y + 5, str(i + 1), 13, 700, "#fff", "middle")
        if name:
            s += text(bx - 5, y + 4, name, 12, 700, anchor="end")
        else:
            s += text(bx - 5, y - 2, "pin", 11.5, 700, RED, "end") + text(bx - 5, y + 11, "cut off", 11.5, 700, RED, "end")
    end = 506
    s += wire([(out, slot[0] - 6), (end, slot[0] - 6)], BLACK)
    s += (f'<path d="M{out} {slot[0] + 8}H{leg}V{slot[2] - 8}H{out}" fill="none" '
          'stroke="#777" stroke-width="3" stroke-linejoin="round"/>')
    s += wire([(out, slot[1]), (end, slot[1])], RED)
    s += f'<ellipse cx="{leg}" cy="{slot[1] + 18}" rx="12" ry="11" fill="#2F6FD0" stroke="#17407f" stroke-width="2"/>'
    s += text(leg + 18, slot[1] + 19, "100 nF", 12.5, 700, "#17407f")
    s += text(leg + 18, slot[1] + 32, "slot 1 to 3", 11, 400, "#17407f")
    s += (f'<path d="M{out} {slot[2] + 8}H{leg}V{slot[3] - 8}H{out}" fill="none" '
          'stroke="#777" stroke-width="3" stroke-linejoin="round"/>')
    ry = (slot[2] + slot[3]) / 2
    s += rect(leg - 7, ry - 11, 14, 22, "#E8D9A0", "#7A6A2E", 1.5, 4)
    for dy, c in ((-7, "#7a4419"), (-2, "#111"), (3, "#c62828"), (7, "#b8962e")):
        s += f'<rect x="{leg - 7}" y="{ry + dy - 1}" width="14" height="2.5" fill="{c}"/>'
    s += text(leg + 18, ry - 1, "1 k&#937;", 12.5, 700, "#7A5A1E")
    s += text(leg + 18, ry + 12, "slot 3 to 4", 11, 400, "#7A5A1E")
    s += wire([(out, slot[3] + 6), (end, slot[3] + 6)], WHITE)
    for y, name in ((slot[0] - 6, "BLACK"), (slot[1], "RED"), (slot[3] + 6, "WHITE")):
        s += text(end + 7, y + 4.5, name, 12, 700)
    return svg(222, s, SIDE_W)


def draw_p4_block():
    s = text(0, 14, "Where the block plugs in", 14, 700)
    s += text(0, 31, "Back of the board, header at the bottom.", 12, 700, GREEN)
    s += header_rows(24, 100, 38, ["GND", "52", "51", "50", "49"], ["48", "47", "46", "GND", "32"],
                     {(0, 0): BLACK, (0, 1): RED, (0, 2): WHITE})
    s += rect(2, 101, 121, 28, "none", "#FFE14D", 3.5, 5)
    s += text(200, 119, "&#9664; this row", 12.5, 700, GREEN)
    s += text(200, 145, "not this one", 12.5, 700, RED)
    s += text(5, 172, "board edge", 11, 400, "#666")
    s += '<line x1="70" y1="168" x2="194" y2="168" stroke="#999" stroke-width="1.5" stroke-dasharray="5 4"/>'
    s += text(0, 196, "The holes NEAREST the labels, at", 12.5, 700)
    s += text(0, 212, "the end away from the RTC plug.", 12.5, 700)
    # the block as it looks plugged in, same view: screws facing you, wires
    # leaving over the labels (as in the build photos)
    bx, by = 300, 146
    slot = [bx + 36 + i * 62 for i in range(4)]
    s += text(290, 14, "What goes in each slot", 14, 700)
    s += text(290, 31, "Slot 1 on the left, wires going up.", 12, 700, GREEN)
    s += rect(bx, by, 254, 46, "#2E8B57", "#1E5C34", 2, 4)
    for i, (x, name) in enumerate(zip(slot, ("GND", "52", "51", None))):
        s += screw(x, by + 20, 9) + text(x - 21, by + 26, str(i + 1), 13, 700, "#fff", "middle")
        if name:
            s += text(x, by + 63, "&#8595; " + name, 13, 700, anchor="middle")
        else:
            s += text(x, by + 63, "pin cut off", 12, 700, RED, "middle")
    top, leg = 62, by - 26
    s += wire([(slot[0] - 6, by), (slot[0] - 6, top)], BLACK)
    # capacitor, slot 1 to slot 3, passing behind the red wire
    s += (f'<path d="M{slot[0] + 9} {by}V{leg}H{slot[2] - 9}V{by}" fill="none" '
          'stroke="#777" stroke-width="3" stroke-linejoin="round"/>')
    s += wire([(slot[1], by), (slot[1], top)], RED)
    s += f'<ellipse cx="{slot[1] + 30}" cy="{leg}" rx="15" ry="12" fill="#2F6FD0" stroke="#17407f" stroke-width="2"/>'
    s += text(slot[1] + 35, leg - 34, "100 nF", 12.5, 700, "#17407f", "middle")
    s += text(slot[1] + 35, leg - 20, "slot 1 to 3", 11, 400, "#17407f", "middle")
    # resistor, slot 3 to slot 4
    s += (f'<path d="M{slot[2] + 9} {by}V{leg}H{slot[3] - 9}V{by}" fill="none" '
          'stroke="#777" stroke-width="3" stroke-linejoin="round"/>')
    rx = (slot[2] + slot[3]) / 2
    s += rect(rx - 16, leg - 8, 32, 16, "#E8D9A0", "#7A6A2E", 1.5, 5)
    for dx, c in ((-10, "#7a4419"), (-4, "#111"), (2, "#c62828"), (9, "#b8962e")):
        s += f'<rect x="{rx + dx - 1.5}" y="{leg - 8}" width="3.5" height="16" fill="{c}"/>'
    s += text(rx + 1, leg - 34, "1 k&#937;", 12.5, 700, "#7A5A1E", "middle")
    s += text(rx + 1, leg - 20, "slot 3 to 4", 11, 400, "#7A5A1E", "middle")
    s += wire([(slot[3] + 8, by), (slot[3] + 8, top)], WHITE)
    for x, name in ((slot[0] - 6, "BLACK"), (slot[1], "RED"), (slot[3] + 8, "WHITE")):
        s += text(x, top - 9, name, 12.5, 700, anchor="middle")
    return svg(222, s, SIDE_W)


def draw_p4_machine():
    ys = [44, 106, 176, 232]
    s = text(0, 14, "The other end of the cable", 14, 700)
    s += rect(56, 34, 170, 116, "#3E9E5B", "#1E5C34", 2, 8)
    s += text(134, 48, "opto module", 11.5, 700, "#fff", "middle")
    s += rect(124, 80, 32, 24, "#1c1c1c", r=3)
    s += '<circle cx="108" cy="92" r="6" fill="#ff5a4a" stroke="#fff" stroke-width="1.5"/>'
    for y, name in ((62, "IO +"), (126, "GND &#8722;")):
        s += screw(70, y) + text(84, y + 5, name, 13, 700, "#fff")
    for y, name in ((60, "VCC"), (92, "OUT"), (130, "GND")):
        s += screw(212, y) + text(198, y + 5, name, 13, 700, "#fff", "end")
    s += cross(212, 60, 5) + text(228, 64, "empty", 11, 700, RED)
    s += wire([(8, 62), (62, 62)], RED) + text(30, 53, "RED", 12.5, 700, anchor="middle")
    s += wire([(8, 126), (62, 126)], BLACK) + text(30, 117, "BLACK", 12.5, 700, anchor="middle")
    s += wire([(220, 92), (262, 92), (267, 44), (278, 44)], "#E8782E")
    s += wire([(220, 130), (248, 130), (262, 106), (278, 106)], BLACK)
    s += wire([(62, 130), (40, 146), (40, 176), (278, 176)], BLACK)
    s += wire([(8, 232), (278, 232)], WHITE) + text(30, 223, "WHITE", 12.5, 700, anchor="middle")
    s += text(158, 194, "second black wire, same GND &#8722; screw", 11.5, 400, "#444", "middle")
    s += text(158, 250, "straight past the module", 11.5, 400, "#444", "middle")
    s += machine_end(286, ys, ["#E8782E", BLACK, BLACK, WHITE], SIDE_W, 180)
    return svg(262, s, SIDE_W)


def draw_link_header_x():
    s = text(0, 14, "Apollo end: the 14-way plug", 14, 700)
    s += text(0, 31, "Back of the board, USB connectors on the left. The plug goes on the BOTTOM end.", 12, 700, GREEN)
    s += x_back((13, 19))
    x, y, p = 262, 62, 22
    s += '<path d="M54 121L250 50M54 155L250 206" stroke="#c9a800" stroke-width="1.5" stroke-dasharray="4 3"/>'
    s += header_cols(x, y, p, ["GND", "IO5", "RXD", "TXD", "GND", "5V", "5V"],
                     ["IO4", "IO3", "GND", "IO2", "SCL", "SDA", "3V3"],
                     {(1, 0): YELLOW, (1, 1): BLUE, (0, 1): GREEN, (0, 4): WHITE, (0, 5): RED})
    s += rect(x - 4, y - p / 2 - 4, 64, p * 7 + 8, "none", "#1c1c1c", 3, 6)
    for row, name, pin, c in ((1, "SENSE", "IO5", GREEN), (4, "GND", "GND", "#1c1c1c"), (5, "5V", "5V", RED)):
        label = f"{name} &#8594; {pin}" if name != pin else name
        w = 92 if name != pin else 34
        s += rect(x - 20 - w, y + row * p - 10, w + 4, 20, "#fff", r=2)
        s += text(x - 20, y + row * p + 5, label, 13, 700, c, "end")
    for row, name, pin, c in ((0, "CTRL", "IO4", "#8a6800"), (1, "DRV", "IO3", BLUE)):
        s += text(x + 162, y + row * p + 5, f"{pin} &#8592; {name}", 13, 700, c)
    s += text(x + 162, y + 4 * p + 4, "the other 9", 11.5, 400, "#444")
    s += text(x + 162, y + 4 * p + 18, "stay empty", 11.5, 400, "#444")
    return svg(222, s, SIDE_W)


def draw_link_header():
    s = text(0, 14, "Apollo end: the 14-way plug", 14, 700)
    s += text(0, 31, "Back of the board, header at the bottom. The plug goes on the end by the RTC plug.", 12, 700, GREEN)
    top = ["4", "3", "GND", "2", "SCL", "SDA", "3V3"]
    bottom = ["GND", "5", "38", "37", "GND", "5V", "5V"]
    x, y, p = 116, 120, 50
    s += header_rows(x, y, p, top, bottom,
                     {(0, 0): YELLOW, (0, 1): BLUE, (1, 1): GREEN, (1, 4): WHITE, (1, 5): RED})
    s += rect(x - p / 2 - 4, y - 4, p * 7 + 8, 64, "none", "#1c1c1c", 3, 6)
    s += rect(4, y, 78, 56, "#2b2b2b", r=3)
    s += text(43, y + 25, "rest of the", 11, 400, "#ccc", "middle")
    s += text(43, y + 39, "header", 11, 400, "#ccc", "middle")
    s += rect(x + p * 6.5 + 20, y + 4, 56, 44, "#efe9dc", "#8a8167", 2, 4)
    s += text(x + p * 6.5 + 48, y + 31, "RTC", 13, 700, anchor="middle")
    for col, name, c in ((0, "CTRL", "#8a6800"), (1, "DRV", BLUE)):
        s += text(x + col * p, y - 56, name, 13, 700, c, "middle")
    for col, name, c in ((1, "SENSE", GREEN), (4, "GND", "#1c1c1c"), (5, "5V", RED)):
        s += text(x + col * p, y + 78, name, 13, 700, c, "middle")
    s += text(x + 2.5 * p, y + 78, "others empty", 11, 400, "#444", "middle")
    return svg(222, s, SIDE_W)


def draw_link_machine():
    ys = [44, 100, 170, 226]
    s = text(0, 14, "Link end and machine end", 14, 700)
    s += rect(56, 30, 184, 214, "#4B2A6B", "#2f1846", 2, 12)
    s += text(150, 106, "Apollo Link", 15, 700, "#fff", "middle")
    s += rect(123, 20, 54, 28, "#cfd3d6", "#555", 2, 6)
    s += text(150, 38, "USB-C", 11.5, 700, anchor="middle")
    s += text(150, 62, "PWR", 12, 700, "#fff", "middle")
    s += text(150, 79, "optional, LAST", 12, 700, "#FFE14D", "middle")
    s += '<circle cx="114" cy="150" r="6" fill="#46e07c" stroke="#fff" stroke-width="1.5"/>'
    s += text(125, 148, "green = Apollo", 11, 400, "#fff")
    s += text(125, 161, "has the paddle", 11, 400, "#fff")
    s += rect(48, 58, 22, 172, "#f3f3f3", "#888", 1.5, 3)
    j1 = (("GND", WHITE, "white"), ("5V", RED, "red"), ("DRV", BLUE, "blue"),
          ("SENSE", GREEN, "green"), ("CTRL", YELLOW, "yellow"))
    for i, (name, c, cname) in enumerate(j1):
        y = 76 + i * 34
        s += wire([(6, y), (56, y)], c)
        s += text(74, y + 4, name, 11.5, 700, "#fff")
        s += text(26, y - 7, cname, 11.5, 700, anchor="middle")
    s += rect(228, 58, 22, 172, "#f3f3f3", "#888", 1.5, 3)
    for y, dst, name in ((78, 44, "MW"), (120, 100, "MB"), (174, 170, "P1"), (212, 226, "P2")):
        c = BLUE if name[0] == "M" else YELLOW
        s += wire([(242, y), (254, y), (264, dst), (278, dst)], c)
        s += text(223, y + 4, name, 12.5, 700, "#fff", "end")
    s += machine_end(286, ys, [BLUE, BLUE, YELLOW, YELLOW], SIDE_W, 180)
    return svg(256, s, SIDE_W)


def draw_plug_x():
    """Install sheet: the finished X 8 inch box from behind, plugs on the left,
    and the made-up plug on the bottom end of its header."""
    s = rect(1, 4, 186, 120, "#303134", "#111", 2, 9)
    s += '<path d="M2 26H5Q9 27 9 32V96Q9 101 5 102H2Z" fill="#17181a" stroke="#55585c" stroke-width="1"/>'
    for x, y in ((8, 15), (104, 11), (180, 15), (70, 24), (131, 24), (70, 104), (131, 104),
                 (8, 113), (94, 117), (180, 113)):
        s += f'<circle cx="{x}" cy="{y}" r="2.4" fill="#1b1c1e" stroke="#606366" stroke-width=".8"/>'
    for row in range(3):
        for x in (154, 164):
            s += rect(x, 26 + row * 4, 8, 2, "#0c0c0c", r=1)
    s += rect(66, 30, 9, 51, "#0c0c0c", "#77797c", .8, 1)
    s += rect(63.5, 61.5, 14, 22, "none", "#FFE14D", 2.5, 3)
    s += text(16, 68, "plugs", 11, 700, "#fff") + '<path d="M15 74H30M20 70L15 74L20 78" stroke="#fff" stroke-width="1.8" fill="none"/>'
    s += '<path d="M79 62L212 3M79 83L212 129" stroke="#c9a800" stroke-width="1.5" stroke-dasharray="4 3"/>'
    s += rect(206, 0, 134, 132, "#303134", r=3) + rect(214, 0, 32, 130, "#0c0c0c", "#77797c", 1, 2)
    for i, (y, c) in enumerate(((22, YELLOW), (36, GREEN), (50, BLUE), (82, WHITE), (110, RED))):
        s += wire([(250, y), (264, y), (296, 52 + i * 7)], c, 4)
    s += '<path d="M294 66H340" stroke="#0a0a0a" stroke-width="42"/><path d="M294 45H340M294 87H340" stroke="#77797c" stroke-width="1"/>'
    s += rect(210, 6, 42, 120, "#111", "#999", 2, 4)
    for i in range(5):
        s += f'<line x1="{219 + i * 6}" y1="14" x2="{219 + i * 6}" y2="118" stroke="#555" stroke-width="1.5"/>'
    s += text(284, 26, "yellow", 12.5, 700, "#fff") + text(284, 116, "red", 12.5, 700, "#fff")
    return svg(132, s, 340)


def draw_link_install():
    ys = [44, 100, 170, 226]
    s = rect(150, 30, 200, 214, "#4B2A6B", "#2f1846", 2, 12)
    s += text(250, 128, "Apollo Link", 17, 700, "#fff", "middle")
    s += rect(223, 20, 54, 28, "#cfd3d6", "#555", 2, 6)
    s += text(250, 38, "USB-C", 11.5, 700, anchor="middle")
    s += text(250, 64, "leave EMPTY", 12.5, 700, "#FFE14D", "middle")
    s += text(250, 79, "until the test passes", 12, 400, "#FFE14D", "middle")
    s += '<circle cx="196" cy="160" r="7" fill="#46e07c" stroke="#fff" stroke-width="1.5"/>'
    s += text(210, 164, "green LED", 12, 700, "#fff")
    s += '<path d="M8 144H118" stroke="#1c1c1c" stroke-width="20" stroke-linecap="round"/>'
    s += text(8, 124, "cable to Apollo", 13, 700)
    for i, c in enumerate((WHITE, RED, BLUE, GREEN, YELLOW)):
        s += wire([(116, 136 + i * 4), (128, 116 + i * 14), (150, 116 + i * 14)], c, 3)
    s += rect(142, 102, 22, 84, "#f3f3f3", "#888", 1.5, 3)
    s += rect(338, 58, 22, 172, "#f3f3f3", "#888", 1.5, 3)
    for y, dst, name in ((78, 44, "MW"), (120, 100, "MB"), (174, 170, "P1"), (212, 226, "P2")):
        c = BLUE if name[0] == "M" else YELLOW
        s += wire([(352, y), (366, y), (384, dst), (436, dst)], c)
        s += text(333, y + 4, name, 12.5, 700, "#fff", "end")
    s += text(388, 77, "BLUE pair", 13, 700, BLUE) + text(388, 203, "YELLOW pair", 13, 700, "#8a6800")
    s += machine_end(446, ys, [BLUE, BLUE, YELLOW, YELLOW], 744, 184)
    return f'<svg viewBox="0 9 744 246" width="620" height="205">{s}</svg>'


# --- Page --------------------------------------------------------------------

def photo(name, box, w, turn=0):
    """Crop a photo of the guide and inline it. Re-encoding drops metadata."""
    im = Image.open(PHOTOS / name).convert("RGB").crop(box).rotate(turn, expand=True)
    im.thumbnail((w * 3, w * 3))
    buf = io.BytesIO()
    im.save(buf, "JPEG", quality=82)
    return "data:image/jpeg;base64," + base64.b64encode(buf.getvalue()).decode()


CSS = """
@page { size: 8.5in 11in; margin: 0 }
* { box-sizing: border-box; margin: 0; padding: 0 }
body { width: 816px; height: 1056px; padding: 26px 36px 18px; background: #fff; color: #1c1c1c;
  font: 13px/1.32 Helvetica, Arial, sans-serif; -webkit-print-color-adjust: exact; overflow: hidden;
  display: flex; flex-direction: column; justify-content: space-between }
svg { display: block; font-family: Helvetica, Arial, sans-serif }
header { display: flex; justify-content: space-between; align-items: flex-end;
  border-bottom: 4px solid #1c1c1c; padding-bottom: 7px }
h1 { font-size: 25px; line-height: 1.1 } header p { font-size: 14px; margin-top: 3px }
.no { font-size: 12px; text-align: right; color: #444; white-space: nowrap }
.warn { background: #1c1c1c; color: #fff; font-weight: 700; font-size: 14.5px; padding: 7px 12px; border-radius: 6px }
h2 { font-size: 14px; margin-bottom: 4px }
.need { border: 1.5px solid #bbb; border-radius: 8px; padding: 8px 10px; background: #f6f6f3 }
.need ul { list-style: none } h3 { font-size: 13px; margin-bottom: 4px; color: #B5532A }
.lists { display: grid; grid-template-columns: 1fr 1fr; gap: 6px 14px }
.top { display: flex; gap: 10px; align-items: stretch; margin: 0 -8px }
.side { width: 176px; flex: none; display: flex; flex-direction: column } .top .need { padding: 6px 8px 4px 10px } .top .lists { grid-template-columns: 1fr }
.top > div:last-child { flex: 1; display: flex; flex-direction: column; gap: 8px }
.top .box { padding-bottom: 2px } .top .draw { margin: 0 }
.top .need:only-child { flex: 1 } .top .lists { gap: 12px } .top .box { padding-bottom: 5px }
.top figure { margin: auto } .top figure img { margin: 0 auto }
.box { position: relative; padding: 0 0 4px 20px }
.box::before { content: ""; display: inline-block; width: 11px; height: 11px;
  border: 1.5px solid #1c1c1c; position: absolute; left: 0; top: 2px }
.draw { border: 1.5px solid #bbb; border-radius: 8px; padding: 8px 0; margin: 0 -8px; display: flex; justify-content: center }
.cols { display: grid; grid-template-columns: minmax(0, 1fr) minmax(0, 1fr); gap: 0 26px }
.top + .cols { grid-template-columns: minmax(0, 43fr) minmax(0, 57fr) } .top + .cols .beside { height: 50px } .top + .cols .below { height: 68px }
ol { list-style: none; counter-reset: n var(--from, 0) }
ol li { counter-increment: n; position: relative; padding: 0 0 4px 28px }
ol li::before { content: counter(n); position: absolute; left: 0; top: 0; width: 20px; height: 20px;
  border-radius: 50%; background: #2460C8; color: #fff; font-weight: 700; font-size: 12px; line-height: 20px; text-align: center }
li img { border-radius: 6px } li .below { display: block; height: 78px; margin: 4px 0 2px }
li .beside { float: right; height: 72px; margin: 0 0 2px 10px } ol li { display: flow-root }
figure { position: relative; flex: none } figure img { display: block; border-radius: 6px }
figcaption { font-size: 11.5px; margin-top: 2px; text-align: center }
.tight .draw { padding: 4px 0 } .tight .warn { padding: 4px 12px } .tight ol li { padding-bottom: 2px }
.roomy { font-size: 14.5px } .roomy li { padding-bottom: 9px } .roomy .need { margin-bottom: 14px } .roomy .need li { padding-bottom: 5px } .roomy h2 { font-size: 16px; margin-bottom: 7px }
.install { font-size: 13.2px; padding-top: 22px } .install .draw { margin: 0; padding: 7px 0 } .install ol li { padding-bottom: 5px } .install h2 { font-size: 15.5px; margin-bottom: 4px }
.install .cols { gap: 0 26px; grid-template-columns: minmax(0, 45fr) minmax(0, 55fr) } .install .cols > div { display: flex; flex-direction: column; gap: 9px }
.plugs { display: grid; grid-template-columns: 372px 1fr; gap: 10px } .plugs > div { border: 1.5px solid #bbb; border-radius: 8px; padding: 8px 10px }
.plugs p { font-size: 12.5px; margin-bottom: 5px } .plugs img { display: block; width: 100%; border-radius: 5px }
.care { display: grid; grid-template-columns: 1fr 1fr; gap: 10px } .care div { border: 2px solid #D63230; border-radius: 6px; background: #fdeeed; padding: 5px 10px }
.care b { color: #B3201E }
.opt { border: 2px dashed #8a6800; border-radius: 8px; padding: 8px 10px 3px; background: #fffbea }
footer { border-top: 1.5px solid #bbb; padding-top: 6px; font-size: 11.5px; color: #333 }
"""

def step_photo(name, box, turn, cls):
    return f'<img class="{cls}" src="{photo(name, box, 230, turn)}">'


ACCESS = [
    "<b>Unplug the Micra.</b> Take off its top panel.",
    "At the front, find the black sleeve with a <b>white and a black wire</b>, each with a plug. "
    "Hard to reach? First pull the two white connectors off the brass fittings."
    + step_photo("micra-top-loom.jpg", (130, 390, 640, 600), 0, "below"),
    step_photo("micra-loom-tap.jpg", (300, 350, 800, 720), 0, "beside")
    + "Pull both plugs apart. You now have <b>four loose ends</b>.",
]


def ol(items, start=0):
    lis = "".join(f"<li>{i}</li>" for i in items)
    return f'<ol style="--from:{start}">{lis}</ol>'


def page(n, title, boards, warn, parts, drawings, left, right, undo, tools, cls="", part_photo=""):
    def checklist_of(title, items):
        checks = "".join(f'<li class="box">{i}</li>' for i in items)
        return f'<div><h3>{title}</h3><ul>{checks}</ul></div>'

    need = (f'<div class="need"><h2>You need</h2><div class="lists">{checklist_of("Parts", parts)}'
            f'{checklist_of("Tools", tools)}</div></div>')
    framed = "".join(f'<div class="draw">{d}</div>' for d in drawings)
    if len(drawings) > 1:  # the checklist down the left, the drawings stacked beside it
        draws = f'<div class="top"><div class="side">{need}{part_photo}</div><div>{framed}</div></div>'
    else:
        draws, left = framed, need + left
    return f"""<!doctype html><meta charset="utf-8"><title>Apollo 2 wiring: {title}</title><style>{CSS}</style><body class="{cls}">
<header><div><h1>{title}</h1><p>For: <b>{boards}</b></p></div>
<div class="no">Apollo 2 paddle wiring<br>Sheet {n} of 6</div></header>
<div class="warn">{warn}</div>
{draws}
<div class="cols"><div>{left}</div><div>{right}</div></div>
<footer>{undo} DIY modification, not endorsed by La Marzocco, at your own risk.
Photos and background: <b>github.com/mlsorensen/Apollo2</b>, docs/WIRING.md</footer>"""


UNDO = ("<b>With this cable the paddle works only while Apollo is running.</b> To go back to stock: "
        "unplug A, B, C, D and push the Micra's own plugs back together, white to white and black to black.")
WARN = "UNPLUG THE MICRA FROM THE WALL before you open it. Match the letters A, B, C, D."
PLUG = "Plug in <b>A, B, C, D</b> as drawn."
FLIP = "<b>Test, Micra still unplugged:</b> with Apollo on, flip the paddle. The shot timer must run."
CLOSE = "Refit any connectors you pulled off, then the top panel. On Home, pick <b>Auto shot</b>."
# With a scale saved, Auto shot refuses a flip while the scale is away (and up to
# v1.6 Shot detect never ran the timer from the paddle): a good cable would fail.
MANUAL = " Scale already saved? Tap the shot mode on Home to <b>Manual</b> for the tests."
TEST = ("Meter on continuity, <b>red probe on A, black on B</b>. Touch C and D together: it beeps. "
        "Let go: it stops.")
TOOLS = ["wire stripper", "bullet plug crimper", "small screwdriver", "multimeter"]
LINK_TOOLS = ["wire stripper", "bullet plug crimper", "JST PH crimper",
              "multimeter", "pliers or small vise"]

# title size, board names, is it an X (vertical header)
P4_5_43 = ("5&#8243; / 4.3&#8243;", "ESP32-P4-WIFI6-Touch-LCD-5 and -4.3", False)
P4_X8 = ("X 8&#8243;", "ESP32-P4-WIFI6-Touch-LCD-X, 8&#8243;", True)


def block_photo(x_board):
    """The finished block, turned to match the drawing on the same sheet."""
    src = photo("paddle-rc-terminal.jpg", (300, 110, 910, 640), 200, 180 if x_board else -90)
    size = "height:96px" if x_board else "height:104px"
    return (f'<figure><img src="{src}" style="{size}">'
            '<figcaption>The finished 4-slot block</figcaption></figure>')


def opto_sheet(n, size, boards, x_board):
    return page(
        n, f"Paddle wiring: P4 {size}, opto cable", boards, WARN,
        ["3-wire cable", "PC817 opto module", "4-slot screw block, 2.54 mm pins", "1 k&#937; resistor",
         "100 nF capacitor", "4 bullet plugs: 2 male, 2 female", "heat-shrink"],
        [draw_p4_block_x() if x_board else draw_p4_block(), draw_p4_machine()],
        "<h2>Make and test the cable</h2>" + ol([
            "Build the block and the module end as drawn.",
            "<b>Power Apollo off</b>, then plug in the block.",
            "Power on. In <b>Settings &#8594; Micra &#8594; Controls</b> set <b>Wired paddle</b> on and "
            "<b>Paddle wiring</b> to <b>Opto cable</b>." + MANUAL,
            TEST + " The module's red LED lights too. If <i>Paddle disconnected</i> pops up, tap Reset.",
            "Cover the module in heat-shrink, and the block's screws with tape.",
        ]),
        "<h2>Install it</h2>" + ol(ACCESS + [
            PLUG + " Tuck the module by the hot-water tap.", FLIP, CLOSE], 5), UNDO, TOOLS, part_photo=block_photo(x_board))


def link_sheet(n, size, boards, x_board):
    return page(
        n, f"Paddle wiring: P4 {size}, Apollo Link", boards,
        "UNPLUG THE MICRA FROM THE WALL before you open it. The Link's USB-C is optional. If you use it, "
        "plug it in LAST: with power on, a plug the wrong way round can destroy the display.",
        ["Apollo Link board", "5-wire cable", "14-way (2 &#215; 7) plug, Omron XG2A-1401", "JST PHR-5 and PHR-4 plugs + crimp pins",
         "4 bullet plugs: 2 male, 2 female", "<i>optional:</i> USB-C 5 V adapter, 1.5 A min."],
        [draw_link_header_x() if x_board else draw_link_header(), draw_link_machine()],
        "<h2>Make and test the cable</h2>" + ol([
            "Build the cables as drawn. Squeeze the 14-way plug shut. Colours are examples: <b>go by the printed names</b>.",
            "<b>Link USB-C empty.</b> Plug the cable into Apollo, then power Apollo from its own USB-C.",
            "The Link's <b>green LED must light</b> within seconds. If not, stop: the plug is in the wrong place.",
            "In <b>Settings &#8594; Micra &#8594; Controls</b> set <b>Wired paddle</b> on and "
            "<b>Paddle wiring</b> to <b>Apollo Link</b>." + MANUAL,
            "Meter on continuity across A and B. Touch C and D together: it beeps and the shot timer runs. "
            "Let go: <b>both stop</b>. If not, the 14-way plug is the wrong way round.",
            "Power Apollo off, touch C and D again: <b>it must still beep</b>.",
        ]),
        "<h2>Install it</h2>" + ol(ACCESS + [
            PLUG + " Mount the Link low, clear of the brew head.",
            "<b>Test, Micra still unplugged, Link USB-C empty:</b> "
            "with Apollo on, flip the paddle. The shot timer must run.",
            "<b>Optional, once the test passes:</b> unplug Apollo's own USB-C, then plug the adapter into the Link.",
            CLOSE], 6),
        "<b>With the Link, the paddle still works when Apollo is off.</b>", LINK_TOOLS, "tight")


def install_sheet():
    """The Link with its cables already made: no parts, no crimping."""
    head = photo("link-apollo-header.jpg", (195, 180, 1024, 475), 352, 180)
    connect = ol([
        ACCESS[0],
        "<b>Route the black Apollo cable</b> through the machine, and into the brew head enclosure if you need it there. "
        "Connect neither end yet.",
        "Inside, toward the <b>front of the machine</b>, find the black sleeve with a <b>white and a black wire</b>, each with a plug. "
        "Hard to reach? First pull the two white connectors off the brass fittings.",
        "Pull both plugs apart. You now have <b>four loose ends</b>.",
        "Click the <b>blue and yellow cable</b> into the Link.",
        "Join <b>A, B, C, D</b>: blue pair to the thin wires, yellow pair to the thick ones. "
        "Optional: wrap each joint in electrical tape.",
        "Click the <b>black cable</b> into the Link. No USB-C yet.",
        "With <b>Apollo powered off</b>, push the 14-way plug onto its back as pictured, "
        "<b>red wire at the end</b> of the header.",
    ])
    test = ol([
        "Keep the Link in view. Power Apollo from <b>its own USB-C</b>.",
        "In <b>Settings &#8594; Micra &#8594; Controls</b> set <b>Wired paddle</b> on and "
        "<b>Paddle wiring</b> to <b>Apollo Link</b>. The <b>green LED must be lit</b>.",
        "Flip the paddle: <b>the shot timer runs</b>. Flip it back: <b>it stops</b>. "
        "Note: switch the shot mode to Manual if no scale is available.",
    ], 8)
    power = ol([
        "Route a USB-C cable through the machine to the Link. Unplug Apollo's own USB-C, then power the Link (5&nbsp;V, 1.5&nbsp;A min.). "
        "<b>Apollo and the green LED must come on.</b>",
    ], 11)
    finish = ol([
        "Tuck the Link in on the left, below the hot water tube.",
        "<b>Test again:</b> green LED lit, and the timer follows the paddle.",
        "Refit any connectors you pulled off, then the top panel. Plug the Micra in. On Home, pick <b>Auto shot</b>.",
    ], 12)
    return f"""<!doctype html><meta charset="utf-8"><title>Apollo 2: installing the Apollo Link</title><style>{CSS}</style><body class="install">
<header><div><h1>Installing the Apollo Link</h1><p>Board and cables ready made. For: <b>ESP32-P4 5&#8243;, 4.3&#8243; and X 8&#8243;</b></p></div>
<div class="no">Apollo 2 paddle wiring<br>Sheet 6 of 6</div></header>
<div class="warn">UNPLUG THE MICRA FROM THE WALL before you open it, and keep it unplugged until the last step.</div>
<div class="care"><div><b>Test the Link before giving it USB-C power.</b><br>A misplaced plug plus power can kill the display.</div>
<div><b>Never pull a cable by its wires.</b><br>Always hold the plug itself, on every connector.</div></div>
<div class="draw">{draw_link_install()}</div>
<div class="plugs"><div><h2>Plug on Apollo: 5&#8243; and 4.3&#8243;</h2><p>Back of the board. Red end by the <b>RTC</b> plug.</p><img src="{head}"></div>
<div><h2>Plug on Apollo: X 8&#8243;</h2><p>Back of the box, plugs on the left. <b>Bottom</b> end, red lowest.</p>{draw_plug_x()}</div></div>
<div class="cols"><div><div><h2>Connect it</h2>{connect}</div></div>
<div><div><h2>Test it, with the Link's USB-C empty</h2>{test}
<p><b>LED dark, or no reaction?</b> Unplug Apollo and check the 14-way plug, then C and D. <b>Do not go on until this test passes.</b></p></div>
<div class="opt"><h2>Optional, after the test: USB-C power</h2>{power}</div>
<div><h2>Tuck it in and close up</h2>{finish}</div></div></div>
<footer><b>With the Link, the paddle still works when Apollo is off.</b> DIY modification, not endorsed by La Marzocco, at your own risk.
Making the cables, photos and background: <b>github.com/mlsorensen/Apollo2</b>, docs/WIRING.md</footer>"""


SHEETS = {
    "wiring-s3-4.3c": lambda: page(
        1, "Paddle wiring: 4.3C", "ESP32-S3-Touch-LCD-4.3C and 4.3C-BOX", WARN,
        ["3-wire cable", "4 bullet plugs: 2 male, 2 female"], [draw_s3()],
        "<h2>Make and test the cable</h2>" + ol([
            "Crimp the four plugs on one end of the cable. <b>Black gets two plugs</b>, B and C.",
            "Power Apollo off. Screw the bare ends into <b>DO0</b> (red), <b>GND</b> (black) and "
            "<b>DI0</b> (white). Go by the printed names.",
            "Power Apollo on. Turn on <b>Settings &#8594; Micra &#8594; Controls &#8594; Wired paddle</b>." + MANUAL,
            TEST + " If <i>Paddle disconnected</i> pops up, tap Reset and try again.",
        ]),
        "<h2>Install it</h2>" + ol(ACCESS + [PLUG, FLIP, CLOSE], 4), UNDO, TOOLS, "roomy"),
    "wiring-p4-5-4.3-opto-cable": lambda: opto_sheet(2, *P4_5_43),
    "wiring-p4-5-4.3-apollo-link": lambda: link_sheet(3, *P4_5_43),
    "wiring-p4-x8-opto-cable": lambda: opto_sheet(4, *P4_X8),
    "wiring-p4-x8-apollo-link": lambda: link_sheet(5, *P4_X8),
    "install-apollo-link": install_sheet,
}


def find_chrome():
    cands = [os.environ.get("CHROME"),
             "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
             *(shutil.which(n) for n in ("google-chrome", "chromium", "chromium-browser", "chrome")),
             *sorted(glob.glob(str(Path.home() / "Library/Caches/ms-playwright/chromium-*/chrome-mac*/*.app/Contents/MacOS/*"))),
             *sorted(glob.glob(str(Path.home() / ".cache/ms-playwright/chromium-*/chrome-linux*/chrome")))]
    for c in cands:
        if c and Path(c).exists():
            return c
    sys.exit("wiring_sheets: no Chrome or Chromium found; set CHROME=/path/to/chrome")


def main():
    chrome = find_chrome()
    OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        for name, build in SHEETS.items():
            src = Path(tmp) / f"{name}.html"
            src.write_text(build(), encoding="utf-8")
            base = [chrome, "--headless", "--disable-gpu", "--hide-scrollbars",
                    f"--user-data-dir={tmp}/profile"]
            pdf, png = OUT / f"{name}.pdf", OUT / f"{name}.png"
            for out, args in ((pdf, ["--no-pdf-header-footer", f"--print-to-pdf={pdf}"]),
                              (png, ["--window-size=816,1056", "--force-device-scale-factor=1.75",
                                     f"--screenshot={png}"])):
                out.unlink(missing_ok=True)
                r = subprocess.run(base + args + [src.as_uri()], capture_output=True, text=True, timeout=120)
                if not out.exists():
                    sys.exit(f"wiring_sheets: {out.name} was not written\n{r.stderr}")
            pages = pdf.read_bytes().count(b"/Type /Page\n")
            if pages != 1:
                sys.exit(f"wiring_sheets: {pdf.name} has {pages} pages, must be 1")
            im = Image.open(png).convert("RGB")
            im.save(png, optimize=True)
            print(f"{pdf.relative_to(ROOT)}  {pdf.stat().st_size // 1024} KB, png {png.stat().st_size // 1024} KB")


if __name__ == "__main__":
    main()
