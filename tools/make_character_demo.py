#!/usr/bin/env python3
"""Generate two original, switchable DX12 figurines: python3 tools/make_character_demo.py <mods_dir>"""

import argparse
import os
import struct
from math import cos, pi, radians, sin, sqrt
from pathlib import Path


INI = b"""[ResourceMesh]
filename=body.vb

[ResourceIndices]
filename=body.ib

[ResourceDiffuse]
filename=outfit.dds

[ResourceSkin]
filename=body.skin

; Synthetic preview key, not a game resource.
[TextureOverridePreview]
hash=a9d00001
match_first_index=0
match_index_count=%d
"""

# Left half of the atlas: painted face. Right: 4 x 4 swatches, shaded bottom to top.
#                  Nova               Ember
SWATCHES = {
    'ink':     ('201941 413569', '32192e 62303a'),
    'coat':    ('312581 5766d8', 'a22a30 f85b35'),
    'light':   ('6448c2 ad94ff', 'e95818 ffb938'),
    'lining':  ('39236d 8050c6', '691d35 cb3541'),
    'trim':    ('087cae 29e7e1', 'b3292a ff6833'),
    'glow':    ('50d6f5 c5fff6', 'ffac24 fff29a'),
    'hair':    ('7873df bdfaff', 'cc3623 ffab39'),
    'shade':   ('4b43ae 68bcea', '862034 ec5523'),
    'gold':    ('ed9139 ffe795', 'db7020 ffdd73'),
    'bronze':  ('994a50 f7ab48', '8a3c29 e88933'),
    'star':    ('ffbf45 fffff0', 'ffbe4c fffdd4'),
    'white':   ('d8cff9 fffdf2', 'ffc184 fff9db'),
    'skin':    ('ef947c ffe6bf', 'dd775b ffdca8'),
    'boot':    ('2b214d 715493', '402033 915048'),
    'gem':     ('048acc 82fff5', 'c81e29 ff9862'),
    'steel':   ('7875cc e1fcff', '7890b6 edfcff'),
}


def blend(a, b, t):
    return bytes(round(x + (y - x) * t) for x, y in zip(a, b))


def face(x, y, ember):
    """Paint in local coordinates of the head, +Y up. Both catchlights face left."""
    ink = (55, 27, 50) if ember else (32, 23, 64)
    white = (255, 255, 246)
    u = abs(x)
    dx, dy = u - .365, y + .12
    if ((abs(x + .045) - .365) / .046) ** 2 + ((dy - .083) / .055) ** 2 < 1:
        return white
    if (dx - .058) ** 2 + (dy + .105) ** 2 < .023 ** 2:
        return white
    if (dx / .151) ** 2 + (dy / .213) ** 2 < 1:
        if (dx / .132) ** 2 + ((dy + .02) / .182) ** 2 >= 1:
            return ink
        if (dx / .119) ** 2 + ((dy + .01) / .188) ** 2 >= 1:
            return white
        if (dx / .083) ** 2 + ((dy - .049) / .145) ** 2 < 1:
            return ink
        iris = (255, 180, 36) if ember else (54, 238, 243)
        return blend(ink, iris, max(0, min(1, (.08 - dy) * 4)))
    if .084 < dx < .195 and abs(dy - .09 - .36 * dx) < .24 * (.2 - dx):
        return ink
    if abs(dx) < .125 and abs(y - .2 + 2 * dx * dx - (.32 * dx if ember else 0)) < .018:
        return ink
    if ember and (x / .124) ** 2 + ((y + .425) / .09) ** 2 < 1 and y < -.38:
        return (255, 129, 124) if y < -.45 else (116, 39, 56)
    if not ember and u < .112 and abs(y + .431 - 3.2 * x * x) < .016:
        return ink
    cheek = ((u - .565) / .218) ** 2 + ((y + .315) / .12) ** 2
    if (u - .54) ** 2 + (y + .292) ** 2 < .020 ** 2 or (u - .62) ** 2 + (y + .31) ** 2 < .014 ** 2:
        return white
    skin = (255, 211, 167) if ember else (255, 222, 197)
    return blend(skin, (255, 116, 125), .72 * max(0, 1 - cheek))


def texture(ember):
    header = struct.pack('<4s31I', b'DDS ', 124, 0x100f, 256, 512, 512 * 4, 0, 1, *([0] * 11),
                         32, 0x41, 0, 32, 0xff, 0xff00, 0xff0000, 0xff000000, 0x1000, 0, 0, 0, 0)
    pixels = bytearray(header)
    colors = [bytes.fromhex(pair[ember]) for pair in SWATCHES.values()]
    for y in range(256):
        for x in range(256):
            pixels.extend(face((x - 127.5) / 124, (127.5 - y) / 124, ember))
            pixels.append(255)
        row = y // 64 * 4
        for rgb in colors[row:row + 4]:
            pixels.extend((blend(rgb[:3], rgb[3:], 1 - y % 64 / 63) + b'\xff') * 64)
    return pixels


class Mesh:
    def __init__(self):
        self.vb, self.ib = bytearray(), bytearray()
        self.bones, self.influences = [], bytearray()

    def bone(self, parent, pivot, degrees):
        joint = len(self.bones)
        assert -1 <= parent < joint < 64
        self.bones.append((parent, *pivot, radians(degrees)))
        return joint

    def bind(self, joint, blend_y=None):
        """Bind following parts rigidly, or blend parent to joint over two Y heights."""
        self.joint = joint
        self.blend_y = blend_y

    def skin(self):
        count = len(self.vb) // 32
        assert len(self.influences) == count * 8
        header = struct.pack('<4sII', b'APS1', len(self.bones), count)
        return header + b''.join(struct.pack('<i4f', *b) for b in self.bones) + self.influences

    def polygon(self, material, points):
        # Counterclockwise seen from outside. Keep sharp edges between facets.
        a, b, c, d = points[0], points[1], points[2], points[-1]
        ax, ay, az = (c[i] - a[i] for i in range(3))
        bx, by, bz = (d[i] - b[i] for i in range(3))
        normal = (ay * bz - az * by, az * bx - ax * bz, ax * by - ay * bx)
        length = sqrt(sum(v * v for v in normal))
        assert length > 1e-8, 'degenerate facet'
        normal = tuple(v / length for v in normal)
        # Inset every UV at least four texels, including on the face.
        cx, cy, radius = 128, 128, 124
        if material != 'face':
            row, col = divmod(tuple(SWATCHES).index(material), 4)
            cx, cy, radius = 288 + col * 64, 32 + row * 64, 28
        base = len(self.vb) // 32
        for x, y, z, u, v in points:
            # Smooth only the painted face so a facet boundary never cuts an eye in two.
            if material == 'face':
                normal = (u, v, sqrt(max(0, 1 - u * u - v * v)))
            self.vb.extend(struct.pack('<8f', x, y, z, *normal, (cx + u * radius) / 512,
                                       (cy - v * radius) / 256))
            parent, w = 0, 255
            if self.blend_y:
                parent = self.bones[self.joint][0]
                start, end = self.blend_y
                w = round(255 * max(0, min(1, (y - start) / (end - start))))
            self.influences.extend((self.joint, parent, 0, 0, w, 255 - w, 0, 0))
        for i in range(1, len(points) - 1):
            self.ib.extend(struct.pack('<3I', base, base + i, base + i + 1))

    def loft(self, colors, center, profile, n=12, tilt=0):
        """Stack (Y, radius X, radius Z[, shift X, shift Z]) rings bottom up, then tilt around Z in degrees."""
        ox, oy, oz = center
        ct, st = cos(radians(tilt)), sin(radians(tilt))
        strips = colors.split()
        if len(strips) == 1:
            strips *= len(profile) - 1
        assert len(strips) == len(profile) - 1
        width = max(row[1] for row in profile)
        rings = []
        for y, rx, rz, *shift in profile:
            dx, dz = (shift + [0, 0])[:2]
            v = 2 * (y - profile[0][0]) / (profile[-1][0] - profile[0][0]) - 1
            ring = []
            for i in range(n if rx else 1):
                angle = 2 * pi * i / n
                x, z = rx * sin(angle), rz * cos(angle)
                u = x / width
                ring.append((ox + (x + dx) * ct - y * st, oy + (x + dx) * st + y * ct,
                             oz + z + dz, u, v))
            rings.append(ring)
        if len(rings[0]) > 1:
            self.polygon(strips[0], rings[0][::-1])
        for color, low, high in zip(strips, rings, rings[1:]):
            for i in range(n):
                j = (i + 1) % n
                bottom = low if len(low) == 1 else [low[i], low[j]]
                top = high if len(high) == 1 else [high[j], high[i]]
                back = color == 'face' and n // 4 <= i < 3 * n // 4
                self.polygon('skin' if back else color, bottom + top)
        if len(rings[-1]) > 1:
            self.polygon(strips[-1], rings[-1])

    def oval(self, color, center, size, tilt=0, n=10):
        rx, ry, rz = size
        rows = [(-ry, 0, 0)]
        for i in range(1, n // 2):
            angle = pi * i / (n // 2)
            rows.append((-ry * cos(angle), rx * sin(angle), rz * sin(angle)))
        self.loft(color, center, rows + [(ry, 0, 0)], n, tilt)

    def spark(self, color, center, width, height, depth, points=4):
        """A faceted jewel with long and short rays, raised on both sides."""
        x, y, z = center
        rim = []
        for i in range(2 * points):
            angle = pi * i / points
            r = .42 if i % 2 else 1
            u, v = -sin(angle) * r, cos(angle) * r
            rim.append((x + width * u, y + height * v, z, u, v))
        for a, b in zip(rim, rim[1:] + rim[:1]):
            self.polygon(color, [(x, y, z + depth, 0, 0), a, b])
            self.polygon(color, [(x, y, z - depth, 0, 0), b, a])


def stance(m, guard):
    hips = m.bone(-1, (0, 1.12, 0), 0)
    m.bind(hips)
    for s in (-1, 1):
        x = s * (.46 if guard else .33)
        w = .28 if guard else .24
        m.loft('ink', (x, 0, 0), [(.34, .17, .18), (.84, .19, .19), (1.25, .23, .21, -s * .14, 0)])
        m.loft('ink boot boot gold boot', (x, 0, 0), [
            (0, w, .36, 0, .12), (.09, w + .02, .38, 0, .12), (.22, w, .36, 0, .12),
            (.39, w - .05, .23), (.45, w, .25), (.55, w, .25)])
        m.oval('gold' if guard else 'trim', (x, .25, .345), (w * .83, .106, .118), n=8)
        m.spark('star', (x, .44, .26), .074, .094, .04)
        if guard:
            m.oval('bronze', (x, .66, .16), (.23, .2, .14), n=8)
            m.spark('gold', (x, .66, .296), .16, .16, .05)
    torso = m.bone(hips, (0, 1.12, 0), 4.5)
    m.bind(torso)
    return torso


def nova(m):
    torso = stance(m, False)
    # Split comet tails behind a tiered bell skirt.
    for s in (-1, 1):
        m.loft('glow lining lining', (0, 0, -.48), [
            (.38, 0, 0, s * 1.03, -.25), (.65, .24, .10, s * .87, -.21),
            (1.06, .44, .14, s * .63, -.12), (2.18, .37, .22, s * .22, .2)], 8)
    m.loft('white gold coat coat ink coat', (0, 0, 0), [
        (.84, .82, .6), (.94, .89, .64), (1.0, .88, .63), (1.12, .81, .59),
        (1.57, .49, .39), (1.71, .50, .41), (2.24, .64, .45)], 16)
    for i in range(12):
        a = i * pi / 6
        m.oval('glow', (.75 * sin(a), 1.17, .55 * cos(a)), (.056, .078, .056), n=6)
    m.spark('gold', (0, 1.63, .424), .20, .18, .095)
    hands = {}
    for s in (-1, 1):
        x, y = s * .87, 1.77 if s < 0 else 1.68
        arm = m.bone(torso, (s * .51, y + .33, .09), 4 if s < 0 else 6)
        m.bind(arm, blend_y=(2.2, 1.8))
        m.loft('gold trim light', (x, y, .09), [
            (-.33, .32, .32), (-.26, .32, .32), (-.16, .28, .29), (.49, .195, .2)], 10, s * 48)
        hand = (s * 1.15, y - .24, .28)
        hands[s] = m.bone(arm, hand, -1 if s < 0 else 5)
        m.bind(hands[s])
        m.oval('boot', hand, (.205, .195, .21))
        m.oval('boot', (s * 1.084, y - .18, .473), (.103, .098, .091), -s * 35)
    m.bind(torso)
    m.loft('glow trim coat', (0, 0, 0), [(1.84, .89, .55), (1.90, .91, .57),
                                        (2.03, .82, .54), (2.34, .51, .42)])
    m.oval('white', (0, 2.25, .04), (.7, .186, .55), n=14)
    m.spark('gold', (0, 2.04, .59), .265, .265, .105, 5)
    m.oval('gem', (0, 2.04, .67), (.10, .10, .08), n=8)

    # A golden crescent cradles a double-sided compass rose.
    m.bind(hands[-1])
    m.loft('gold boot gold', (-1.16, 1.54, .42), [
        (-1.25, .038, .038), (-1.06, .068, .068), (.77, .057, .057), (.94, .102, .102)], 8, 17)
    m.spark('glow', (-.79, .341, .42), .09, .135, .085)
    for s in (-1, 1):
        m.loft('gold', (-1.565, 0, .42), [(2.33, 0, 0, .13, 0), (2.435, .17, .103, s * .088, 0),
                                          (2.56, .07, .066, s * .278, 0), (2.72, 0, 0, s * .343, 0)], 8)
    m.spark('gold', (-1.565, 2.85, .42), .421, .465, .17)
    m.spark('gem', (-1.565, 2.85, .42), .308, .35, .245)
    m.spark('star', (-1.565, 2.85, .66), .105, .14, .05)

    head = m.bone(torso, (0, 2.3, .04), 4)
    m.bind(head)
    m.oval('shade', (0, 3.1, -.196), (1.09, 1.02, .93), n=16)
    m.oval('face', (0, 3.1, .11), (.97, .88, .83), n=24)
    for s in (-1, 1):
        m.loft('hair', (0, 0, .42), [(2.23, 0, 0, s * .79, .1), (2.62, .21, .22, s * .91, .03),
                                     (3.13, .241, .27, s * .88, 0), (3.78, .23, .2, s * .71, -.03)], 9)
        m.loft('hair', (0, 0, .72), [(3.06, 0, 0, s * .725, .016), (3.46, .272, .158, s * .525, .02),
                                     (3.81, .30, .18, s * .357, -.15)], 10)
        m.spark('star', (s * .931, 2.68, .675), .118, .166, .05)
        m.oval('trim', (s * .32, 2.683, -.961), (.378, .202, .123), s * 18, 8)
        m.loft('trim', (0, 0, -.81), [(2.107, 0, 0, s * .475, .136), (2.306, .174, .114, s * .334, 0),
                                      (2.647, .124, .088, s * .098, -.17)], 8)
    m.spark('star', (0, 2.65, -1.073), .201, .243, .106, 5)
    m.loft('hair', (0, 0, .8), [(3.27, 0, 0, -.19, .15), (3.59, .34, .167, -.048, .043),
                                (3.83, .315, .152, .122, -.21)], 10)
    # Wide brim, ribbon, slouching crown and dangling star.
    m.loft('ink gold coat trim gold coat coat coat coat', (0, 0, 0), [
        (3.627, 1.32, 1.10), (3.698, 1.665, 1.29), (3.76, 1.65, 1.28), (3.91, 1.026, .912),
        (4.14, .917, .833), (4.2, .886, .8), (4.59, .617, .61, .06, 0),
        (4.91, .401, .413, .308, 0), (5.069, .288, .218, .593, 0), (5.105, 0, 0, 1.075, 0)], 20)
    m.spark('gold', (0, 4.036, .924), .289, .29, .10)
    m.oval('gem', (0, 4.036, 1.015), (.105, .131, .073), n=8)
    for x, y, z, r in [(-.33, 4.42, .599, .09), (.24, 4.718, .517, .134), (.52, 4.383, .551, .056),
                       (0, 4.51, -.64, .15), (-.59, 4.36, -.428, .082), (.35, 4.775, -.464, .068)]:
        m.spark('glow', (x, y, z), r, r * 1.28, .074)
    m.bind(m.bone(head, (1.05, 5.10, 0), -15))
    m.loft('gold', (1.05, 0, 0), [(4.671, .019, .019), (5.103, .019, .019)], 6)
    m.oval('gold', (1.05, 5.10, 0), (.088, .086, .086), n=8)
    m.spark('star', (1.05, 4.611, 0), .206, .234, .09, 5)


def ember(m):
    torso = stance(m, True)
    # A sweeping cream-tipped brush and two windswept scarf ends.
    m.bind(m.bone(torso, (.48, 1.08, -.52), -7))
    m.loft('shade hair hair white white', (0, 0, -.60), [
        (.65, 0, 0, .23, .1), (.873, .54, .29, .662, 0), (1.32, .65, .412, 1.17, -.096),
        (2.046, .44, .34, 1.589, -.123), (2.473, .291, .24, 1.63, -.086), (2.942, 0, 0, 1.32, 0)])
    m.bind(torso)
    for i in range(2):
        m.loft('gold coat', (-.45, 2.14, -.397), [(-1.21 + i * .29, 0, 0, .13, 0),
               (-.94 + i * .28, .18, .093), (.1, .157, .132)], 8, -62 + 27 * i)
    # Keep the hem clear of the fixed knee guards.
    m.bind(torso, blend_y=(.93, 1.41))
    m.loft('gold lining boot gold light light', (0, 0, 0), [
        (.851, .715, .48), (.927, .729, .499), (1.318, .55, .41), (1.51, .538, .412),
        (1.588, .612, .48), (1.93, .714, .501), (2.238, .57, .40)])
    m.loft('gold coat', (0, 0, .502), [(.721, 0, 0, 0, .06), (.908, .211, .055, 0, .02),
                                      (1.346, .186, .055, 0, -.06)], 8)
    m.bind(torso)
    m.loft('boot', (0, 0, 0), [(1.448, .112, .057, -.438, .262), (1.59, .132, .065, -.268, .454),
                               (1.814, .134, .052, .05, .502), (1.964, .134, .063, .226, .478),
                               (2.048, .12, .06, .33, .378)], 8)
    m.oval('gold', (0, 1.409, .436), (.213, .16, .073), n=8)
    m.oval('gem', (0, 1.409, .505), (.1, .094, .054), n=8)
    hands = {}
    for s in (-1, 1):
        arm = m.bone(torso, (s * .55, 2.07, .047), 10 if s < 0 else 8)
        m.bind(arm, blend_y=(2.2, 1.8))
        m.oval('boot', (s * .766, 1.755, .047), (.245, .526, .283), s * 31)
        hand = (s * .995, 1.495, .317)
        hands[s] = m.bone(arm, hand, -5 if s < 0 else 4)
        m.bind(hands[s])
        m.oval('boot', hand, (.223, .222, .262))
        m.bind(torso)
        m.loft('bronze gold light', (s * .756, 1.964, 0), [
            (-.163, .291, .36), (-.112, .363, .387), (-.016, .353, .38), (.266, .175, .194)], 10, -s * 18)
    m.loft('lining coat trim', (0, 0, .022), [(1.95, .531, .496), (2.05, .694, .58),
                                             (2.209, .748, .609), (2.36, .63, .505)])
    m.spark('star', (-.38, 2.107, .554), .128, .14, .06)

    # Broad four-sided sword and a bevelled kite shield with a sun crest.
    m.bind(hands[-1])
    m.loft('gold boot gold steel steel', (-1.02, 1.505, .493), [
        (-.386, .117, .113), (-.27, .078, .08), (.234, .066, .074), (.346, .18, .102),
        (1.664, .168, .085), (2.016, 0, 0)], 4, 26)
    m.oval('boot', (-.953, 1.553, .54), (.139, .088, .103), 37, 8)
    m.oval('gold', (-1.144, 1.759, .497), (.446, .084, .143), 26, 12)
    m.oval('gem', (-1.144, 1.759, .639), (.103, .102, .068), n=8)
    m.spark('star', (-1.547, 2.575, .591), .063, .135, .03)
    m.bind(hands[1])
    for color, z, k in [('bronze', .572, 1), ('gold', .67, .973), ('lining', .743, .82)]:
        bevel = (.572 - z) * .65
        m.loft(color, (.986, 1.482, z), [(-.791 * k, 0, 0, 0, bevel), (-.41 * k, .513 * k, .124),
               (.302 * k, .665 * k, .135), (.618 * k, 0, 0, bevel)], 8)
    m.spark('gold', (.986, 1.479, .902), .414, .454, .091, 8)
    m.oval('light', (.986, 1.479, .984), (.201, .211, .078), n=10)
    m.spark('star', (.986, 1.479, 1.063), .101, .145, .036)

    m.bind(m.bone(torso, (0, 2.3, .02), 4))
    m.oval('shade', (0, 3.047, -.193), (1.12, 1.043, .975), n=16)
    m.oval('face', (0, 3.051, .109), (1.01, .897, .866), n=24)
    for s in (-1, 1):
        # Layer the outer ear, rim and inset toward +Z.
        for color, z, k in [('ink', -.11, 1), ('light', 0, .854), ('white', .143, .59)]:
            m.loft(color, (s * .735, 3.73, z), [(-.445, 0, 0, s * .024, 0), (-.132, .451 * k, .252 * k),
                   (.211 * k, .418 * k, .245 * k), (.963 * k, 0, 0, s * .314 * k, -.56 * (z + .11))], 8)
        for i in range(2):
            m.loft('shade' if i else 'hair', (s * .892, 2.98 + i * .34, .397 - i * .158), [
                (-.39, 0, 0, s * .338, 0), (-.066, .241, .251), (.55, .183, .159, -s * .11, 0)], 8)
        m.loft('hair', (0, 0, .67), [(3.072, 0, 0, s * .746, .162), (3.502, .25, .184, s * .618, -.104),
                                     (3.871, .312, .173, s * .404, -.298)], 9)
        m.loft('shade', (0, 0, -.72), [(2.443, 0, 0, s * .871, .025), (2.979, .346, .25, s * .62, -.103),
                                      (3.583, .292, .229, s * .49, -.024), (3.904, 0, 0, s * .23, .083)], 9)
    m.loft('hair', (0, 0, .442), [(3.524, .797, .33), (3.943, .638, .221, -.03, -.05),
                                   (4.302, 0, 0, .331, -.244)], 11)
    m.loft('bronze gold coat gold', (0, 0, .066), [(3.427, .994, .891), (3.48, 1.042, .923),
                                                (3.55, 1.061, .932), (3.706, .993, .831), (3.764, .944, .795)], 16)
    m.spark('gold', (0, 3.615, 1.016), .338, .319, .086)
    m.oval('gem', (0, 3.622, 1.104), (.125, .171, .094), n=8)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mods_dir', type=Path)
    root = parser.parse_args().mods_dir
    models = [('Nova', nova, False), ('Ember', ember, True)]
    try:
        # Also guard the switched names, or enabling a demo could collide later.
        for name, _, _ in models:
            for folder in (root / name, root / ('DISABLED_' + name)):
                if os.path.lexists(folder):
                    parser.error(f'mod path already exists: {folder}')
        for name, build, disabled in models:
            folder = root / ('DISABLED_' + name if disabled else name)
            mesh = Mesh()
            build(mesh)
            files = {'body.vb': mesh.vb, 'body.ib': mesh.ib, 'body.skin': mesh.skin(),
                     'outfit.dds': texture(build is ember), 'model.ini': INI % (len(mesh.ib) // 4)}
            folder.mkdir(parents=True)
            for name, data in files.items():
                with (folder / name).open('xb') as f:
                    f.write(data)
            print(f'{folder}: {len(mesh.vb) // 32} vertices, {len(mesh.ib) // 12} triangles')
    except OSError as exc:
        parser.error(str(exc))


if __name__ == '__main__':
    main()
