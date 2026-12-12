#!/usr/bin/env python3
"""Render a shaded preview PNG of a 3MF print for the README.

GitHub shows no preview for .3mf files, so `make print-previews` renders each
printable part in hardware/3d-prints/ that the README pictures into
docs/img/. The parts are drawn in their own frame: the 3MF's components keep
their placement inside the object, but the plate placement (an angled print
stays angled on the plate) is undone. Transparent background, so the image
reads on GitHub's light and dark themes.

Needs numpy, trimesh, scipy and Pillow (pip install numpy trimesh scipy pillow).

usage: render_3mf_preview.py IN.3mf OUT.png [--largest] [--yaw 30] [--pitch 35]
                             [--width 1000]
  --largest  draw only the part with the most triangles (drops a loose
             accessory printed beside the main part on the same plate)
"""
import argparse

import numpy as np
import trimesh
from PIL import Image

SUPERSAMPLE = 2
BASE_RGB = np.array([96, 102, 112]) / 255.0  # slate grey
KEY_LIGHT = np.array([-0.35, -0.75, 0.55])
FILL_LIGHT = np.array([0.6, -0.3, 0.2])
EDGE_DEPTH_MM = 1.5  # a depth step this large draws an outline pixel


def load_triangles(path, largest):
    scene = trimesh.load(path, force="scene")
    parts = []
    for node in scene.graph.nodes_geometry:
        transform, name = scene.graph[node]
        parts.append((transform, scene.geometry[name]))
    if largest:
        parts = [max(parts, key=lambda p: len(p[1].faces))]
    # Every part shares the plate item's rotation; undo it so the print is
    # shown upright rather than as it lies on the plate.
    unrotate = np.linalg.inv(parts[0][0][:3, :3])
    tris = []
    for transform, mesh in parts:
        v = (mesh.vertices @ transform[:3, :3].T + transform[:3, 3]) @ unrotate.T
        tris.append(v[mesh.faces])
    tris = np.concatenate(tris)
    return tris - tris.reshape(-1, 3).mean(0)


def render(tris, yaw_deg, pitch_deg, width):
    yaw, pitch = np.radians(yaw_deg), np.radians(pitch_deg)
    rz = np.array([[np.cos(yaw), -np.sin(yaw), 0], [np.sin(yaw), np.cos(yaw), 0], [0, 0, 1]])
    rx = np.array([[1, 0, 0], [0, np.cos(pitch), -np.sin(pitch)],
                   [0, np.sin(pitch), np.cos(pitch)]])
    v = tris @ (rx @ rz).T  # x right, y into the screen, z up

    normals = np.cross(v[:, 1] - v[:, 0], v[:, 2] - v[:, 0])
    normals /= np.linalg.norm(normals, axis=1, keepdims=True) + 1e-12
    normals = np.where((normals[:, 1] > 0)[:, None], -normals, normals)  # face the camera
    key = KEY_LIGHT / np.linalg.norm(KEY_LIGHT)
    fill = FILL_LIGHT / np.linalg.norm(FILL_LIGHT)
    shade = 0.28 + 0.62 * np.clip(normals @ key, 0, 1) + 0.15 * np.clip(normals @ fill, 0, 1)

    xs, depth, zs = v[..., 0], v[..., 1], v[..., 2]
    lo = np.array([xs.min(), zs.min()])
    extent = np.array([xs.max(), zs.max()]) - lo
    margin = 0.04
    span = extent * (1 + 2 * margin)
    height = int(width * span[1] / span[0])
    scale = width * SUPERSAMPLE / span[0]
    wp, hp = width * SUPERSAMPLE, height * SUPERSAMPLE
    px = (xs - lo[0]) * scale + (span[0] - extent[0]) / 2 * scale
    py = hp - ((zs - lo[1]) * scale + (span[1] - extent[1]) / 2 * scale)

    zbuf = np.full((hp, wp), np.inf)
    colour = np.zeros((hp, wp))
    for i in range(len(v)):
        x, y, d = px[i], py[i], depth[i]
        x0, x1 = max(int(np.floor(x.min())), 0), min(int(np.ceil(x.max())), wp - 1)
        y0, y1 = max(int(np.floor(y.min())), 0), min(int(np.ceil(y.max())), hp - 1)
        if x1 < x0 or y1 < y0:
            continue
        gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        den = (y[1] - y[2]) * (x[0] - x[2]) + (x[2] - x[1]) * (y[0] - y[2])
        if abs(den) < 1e-12:
            continue
        a = ((y[1] - y[2]) * (gx - x[2]) + (x[2] - x[1]) * (gy - y[2])) / den
        b = ((y[2] - y[0]) * (gx - x[2]) + (x[0] - x[2]) * (gy - y[2])) / den
        c = 1 - a - b
        inside = (a >= 0) & (b >= 0) & (c >= 0)
        if not inside.any():
            continue
        z = a * d[0] + b * d[1] + c * d[2]
        zsub = zbuf[y0:y1 + 1, x0:x1 + 1]
        nearer = inside & (z < zsub)
        zsub[nearer] = z[nearer]
        colour[y0:y1 + 1, x0:x1 + 1][nearer] = shade[i]

    hit = np.isfinite(zbuf)
    rgb = np.clip(colour[..., None] * BASE_RGB * 1.9, 0, 1)
    solid = np.where(hit, zbuf, 1e9)
    edge = np.zeros_like(hit)
    step = np.abs(np.diff(solid, axis=0)) > EDGE_DEPTH_MM
    edge[1:, :] |= step
    edge[:-1, :] |= step
    step = np.abs(np.diff(solid, axis=1)) > EDGE_DEPTH_MM
    edge[:, 1:] |= step
    edge[:, :-1] |= step
    rgb[edge & hit] *= 0.45
    rgba = np.dstack([rgb * 255, hit * 255]).astype(np.uint8)
    return Image.fromarray(rgba, "RGBA").resize((width, height), Image.LANCZOS)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("src")
    ap.add_argument("out")
    ap.add_argument("--largest", action="store_true")
    ap.add_argument("--yaw", type=float, default=30)
    ap.add_argument("--pitch", type=float, default=35)
    ap.add_argument("--width", type=int, default=1000)
    args = ap.parse_args()
    image = render(load_triangles(args.src, args.largest), args.yaw, args.pitch, args.width)
    image.save(args.out, optimize=True)
    print(f"wrote {args.out} ({image.width}x{image.height})")


if __name__ == "__main__":
    main()
