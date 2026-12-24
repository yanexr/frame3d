"""Rebuild Frame3D's original preview cloth on the CPU.

From the repository root run blender --background --factory-startup --python tools/bake_cloth.py
The checked-in caches use Blender 5.3.0. Simulation results can vary by version.
"""
import math
import struct
from math import sin, cos, radians, sqrt
from pathlib import Path

import bpy
from mathutils import Vector
from mathutils.bvhtree import BVHTree

SIZE = 65


def simulate(drape, width, bend, stop):
    n = SIZE

    # Start from an empty scene and create a collision object.
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.fps = 24
    if drape:
        bpy.ops.mesh.primitive_uv_sphere_add(segments=80, ring_count=48, radius=1)
    else:
        bpy.ops.mesh.primitive_plane_add(size=10)
    body = bpy.context.object
    body.modifiers.new('Support', 'COLLISION')
    body.collision.thickness_outer = 0.012
    body.collision.cloth_friction = 9 if drape else 4
    positions = []
    quads = []
    for y in range(n):
        for x in range(n):
            a, b = ((x / (n - 1) - 0.5) * width, (y / (n - 1) - 0.5) * width)
            z = 0.005 * sin(a * 7 + b * 4) + 0.003 * cos(b * 9 - 6 * a)
            positions.append((a * 0.865 + 0.085, b * 1.065 - 0.085, 1.04 + z) if drape else (a, b, 0.055 + z))
            i = y * n + x
            if x and y:
                quads.append((i - n - 1, i - n, i, i - 1))

    # Build a regular grid in the same order used by the runtime.
    mesh = bpy.data.meshes.new('Cotton')
    mesh.from_pydata(positions, [], quads)
    mesh.update()
    obj = bpy.data.objects.new('Cloth', mesh)
    sc.collection.objects.link(obj)
    if not drape:
        grip = bpy.data.objects.new('Grip', None)
        sc.collection.objects.link(grip)
        pins = [i for i, (x, y, z) in enumerate(positions) if math.hypot(x, y) < 0.135]
        group = obj.vertex_groups.new(name='Pin')
        group.add(pins, 1.0, 'REPLACE')
        hook = obj.modifiers.new('Gather', 'HOOK')
        hook.object = grip
        hook.vertex_indices_set(pins)
        for frame, rot, dz in [(1, 0, 0), (12, 30, 0.19), (32, 118, 0.37), (46, 170, 0.33), (56, 192, 0.086), (66, 200, -0.012)]:
            grip.rotation_euler.z = radians(-rot * 1.18)
            grip.location.z = dz
            grip.keyframe_insert(data_path='rotation_euler', frame=frame)
            grip.keyframe_insert(data_path='location', frame=frame)

    # Let the cloth fall under gravity, with self-collision.
    cloth = obj.modifiers.new('Drape', 'CLOTH')
    s = cloth.settings
    s.quality = 8
    s.mass = 0.27
    s.tension_stiffness = 73
    s.compression_stiffness = 62
    s.shear_stiffness = 34
    s.bending_stiffness = bend
    s.air_damping = 1.6
    s.bending_damping = 3
    if not drape:
        s.vertex_group_mass = 'Pin'
    col = cloth.collision_settings
    col.use_collision = True
    col.distance_min = 0.012
    col.use_self_collision = True
    col.self_distance_min = 0.016
    col.self_friction = 6
    col.collision_quality = 3
    graph = bpy.context.evaluated_depsgraph_get()
    for i in range(1, stop + 1):
        sc.frame_set(i)
        evaluated = obj.evaluated_get(graph)
    return [v.co.copy() for v in evaluated.data.vertices]


def bake(grid, angle, drape):
    n = SIZE
    a = radians(angle)

    # Dampen sub-grid stretch while retaining the edge and all four corners.
    for _ in range(2):
        clean = []
        for i, p in enumerate(grid):
            x = i % n
            y = i // n
            q = p.copy()
            if 0 < x < n - 1:
                q += 0.16 * (grid[i - 1] + grid[i + 1] - 2 * p)
            if 0 < y < n - 1:
                q += 0.16 * (grid[i - n] + grid[i + n] - 2 * p)
            clean.append(q)
        grid = clean
    for p in grid:
        if drape:
            # Settle the flared corners toward the support after the fall.
            r = math.hypot(p.x, p.y)
            if r > 1:
                f = 1 - 0.5 * (r - 1) / r
                p.x *= f
                p.y *= f
            p.z += 0.06 * min(1.2, max(0, -p.z))
            if p.length < 1.014:
                p.length = 1.014
        p.x, p.y = (cos(a) * p.x - sin(a) * p.y, sin(a) * p.x + cos(a) * p.y)
    if drape:
        grid = [Vector((-p.x, p.y, p.z)) for y in range(n) for p in reversed(grid[y * n:(y + 1) * n])]
    quads = [(i - n - 1, i - n, i, i - 1) for i in range(n, len(grid)) if i % n]

    def at(x, y):
        return grid[max(0, min(n - 1, y)) * n + max(0, min(n - 1, x))]

    if not drape:
        # Give the exposed face some loft and relax its sharpest bends.
        for _ in range(3):
            face = []
            for i, p in enumerate(grid):
                x, y = (i % n, i // n)
                left, right, above, below = (at(x - 1, y), at(x + 1, y), at(x, y + 1), at(x, y - 1))
                normal = (right - left).cross(above - below).normalized()
                face.append(p + 0.009 * normal + 0.04 * (left + right + above + below - 4 * p))
            grid = face

    # Art-direct the silhouette after simulation. Ease in a final turn at
    # the pinch and a little slack between the high ridges of the flat sample.
    for p in grid:
        if drape:
            if p.z < 0:
                p.z += .11 * max(0, -p.z) * max(0, 1 - abs(p.x))
            continue
        r = math.hypot(p.x, p.y)
        weight = math.exp(-1.6 * r * r)
        turn = -.63 * math.exp(-2.7 * r * r)
        p.x, p.y = (cos(turn) * p.x - sin(turn) * p.y,
                    sin(turn) * p.x + cos(turn) * p.y)
        p.z += (.045 * sin(7 * p.x - 3 * p.y) * cos(4 * p.y + p.x)
                + .026 * cos(8 * p.y - 2 * p.x)) * (1 - weight)
        p.x -= .055 * weight
        p.y -= .115 * weight

    # Cosine-weighted visibility includes the support and neighbouring folds.
    tree = BVHTree.FromPolygons(grid, quads)
    output = bytearray()
    for j in range(n):
        y = n - 1 - j
        for x in range(n):
            p = at(x, y)
            normal = (at(x + 1, y) - at(x - 1, y)).cross(at(x, y + 1) - at(x, y - 1)).normalized()
            axis = normal.orthogonal().normalized()
            up = normal.cross(axis)
            start = p + normal * 0.002
            occ = 0.0
            for k in range(128):
                az = k * 2.39996323
                r = sqrt((k + 0.5) / 128)
                d = normal * sqrt(1 - r * r) + r * (axis * cos(az) + up * sin(az))
                hit = tree.ray_cast(start, d, 1.3)[3]
                if drape:
                    b = start.dot(d)
                    disc = b * b - start.length_squared + 1
                    if b < 0 and disc > 0:
                        hit = min(hit or 2, -b - sqrt(disc))
                if hit is not None:
                    occ += (1 - hit / 1.3) ** 2
            visibility = max(0.12, 1 - occ / 128)
            output += struct.pack('<3hB', round(8192 * p.x), round(8192 * p.z), round(-8192 * p.y), round(255 * visibility))
    path = Path('src/cloth') / ('drape.bin' if drape else 'folds.bin')
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(output)
    print(path, len(output))


if __name__ == '__main__':
    bake(simulate(True, 4.45, 1.15, 88), 5, True)
    bake(simulate(False, 4.5, 3.2, 44), -10, False)
