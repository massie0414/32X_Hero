#!/usr/bin/env python3
"""hero.glb をスーパー32X 用のデータ (src/hero_data.c) に変換する。

    python tools/convert.py [hero.glb] [--tris 700]

必要なもの: Python 3 + Pillow、PC 用の gcc (C:\32X_Toolchain に入っているもの)
"""
import argparse
import io
import json
import math
import os
import struct
import subprocess
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
FPS = 24
UNIT = 16           # 1m = 16.0 (src/fx.h の UNIT と同じ)
COMPONENT = {5120: "b", 5121: "B", 5122: "h", 5123: "H", 5125: "I", 5126: "f"}
WIDTH = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
CLIPS = ("Idle", "Wave", "Walk")
ATLAS_WIDTH = 256   # src/render.c の描画ループが前提にしている
PALETTE_FIRST = 48  # パレットの 0〜47 は床と文字用 (src/render.c)


class Glb:
    def __init__(self, path):
        data = Path(path).read_bytes()
        if data[:4] != b"glTF":
            raise SystemExit(f"GLB ではありません: {path}")
        n = struct.unpack_from("<I", data, 12)[0]
        self.json = json.loads(data[20:20 + n])
        self.bin = data[28 + n:]

    def view(self, i):
        v = self.json["bufferViews"][i]
        o = v.get("byteOffset", 0)
        return self.bin[o:o + v["byteLength"]]

    def raw(self, i):
        """隙間なく詰まったアクセサのバイト列"""
        a = self.json["accessors"][i]
        v = self.json["bufferViews"][a["bufferView"]]
        size = WIDTH[a["type"]] * struct.calcsize(COMPONENT[a["componentType"]])
        if v.get("byteStride", size) != size:
            raise SystemExit("未対応の並びです")
        o = a.get("byteOffset", 0)
        return self.view(a["bufferView"])[o:o + size * a["count"]]

    def values(self, i):
        a = self.json["accessors"][i]
        w = WIDTH[a["type"]]
        x = struct.unpack(f"<{a['count'] * w}{COMPONENT[a['componentType']]}", self.raw(i))
        return [x[k:k + w] for k in range(0, len(x), w)]

    def image(self, texture):
        src = self.json["textures"][texture["index"]]["source"]
        return Image.open(io.BytesIO(self.view(self.json["images"][src]["bufferView"]))).convert("RGB")


def kind(name):
    if name.startswith("Cape"):
        return 1
    if name == "Head":
        return 2
    if name.endswith(("Hand", "Fingers")):
        return 3
    return 0


def sample(times, values, t, step):
    i = 0
    while i + 1 < len(times) - 1 and times[i + 1][0] <= t:
        i += 1
    a, b = values[i], values[min(i + 1, len(values) - 1)]
    d = times[min(i + 1, len(times) - 1)][0] - times[i][0]
    u = 0 if step or d <= 0 else min(1, max(0, (t - times[i][0]) / d))
    if len(a) == 4 and sum(x * y for x, y in zip(a, b)) < 0:
        b = [-x for x in b]
    r = [x + (y - x) * u for x, y in zip(a, b)]
    if len(a) == 4:
        n = sum(x * x for x in r) ** 0.5
        r = [x / n for x in r]
    return r


def fx(x):
    return round(x * 65536)


def rows(m):
    """glTF の行列 (列ごと) を、行ごとの 3x4 にする"""
    return [[m[c * 4 + r] for c in range(4)] for r in range(3)]


def read_mesh(path):
    data = path.read_bytes()
    nv, nq, nt, ntri = struct.unpack_from("<4i", data)
    o = 16
    verts = [struct.unpack_from("<10f4i", data, o + i * 56) for i in range(nv)]
    o += nv * 56
    quads = [struct.unpack_from("<6HI", data, o + i * 16) for i in range(nq)]
    o += nq * 16
    return verts, quads, struct.unpack_from(f"<{nt}H", data, o), ntri


def lines(values, per=16):
    return ",\n".join("    " + ",".join(values[i:i + per]) for i in range(0, len(values), per))


def emit_mesh(name, mesh, inverse, order, names, place=None):
    """頂点は、ボーンから見た位置 x 重みにしておく。実行時は行列をかけて足すだけになる"""
    verts, quads, _, ntri = mesh
    inf, vout = [], []
    for v in verts:
        p, n, w, b = v[0:3], v[3:6], v[6:10], v[10:14]
        used = [k for k in range(4) if w[k] > 0]
        left = 65536 - sum(fx(w[k]) for k in used[1:])      # 重みの合計をちょうど 1 にする
        m0 = rows(inverse[order[b[0]]])
        nn = [sum(m0[r][c] * n[c] for c in range(3)) for r in range(3)]
        vout.append("{{%d,%d,%d},%d,{%s}}" % (*map(fx, nn), len(used), ",".join(str(b[k]) if k in used else "0" for k in range(3))))
        for k in used:
            m = rows(inverse[order[b[k]]])
            weight = left if k == used[0] else fx(w[k])
            q = [(sum(m[r][c] * p[c] for c in range(3)) + m[r][3]) * UNIT * weight / 65536 for r in range(3)]
            inf.append("{%d,%d,%d,%d}" % (*map(fx, q), weight))

    def is_lining(q):
        """マントの裏地。勇者の側 (前 = +Z) を向いている面"""
        p = [verts[v][:3] for v in q[:4]]
        a, b = ([p[k + 2][i] - p[k][i] for i in range(3)] for k in (0, 1))
        n = [a[(i + 1) % 3] * b[(i + 2) % 3] - a[(i + 2) % 3] * b[(i + 1) % 3] for i in range(3)]
        return all(kind(names[verts[v][10]]) == 1 for v in q[:4]) and n[2] > .25 * sum(c * c for c in n) ** .5

    lining = sum(map(is_lining, quads))
    quads = sorted(quads, key=lambda q: not is_lining(q))       # 裏地を先頭に集める
    qout = ["{{%d,%d,%d,%d},%d,%d,%d}" % (*q[:4], place[q[6]] if place else 0, q[4], q[5]) for q in quads]
    return (f"static const mesh_influence {name}_inf[] = {{\n{lines(inf, 4)}\n}};\n"
            f"static const mesh_vertex {name}_vert[] = {{\n{lines(vout, 4)}\n}};\n"
            f"static const mesh_quad {name}_quad[] = {{\n{lines(qout, 6)}\n}};\n"
            f"const mesh {name} = {{{len(verts)}, {len(quads)}, {ntri}, {lining}, {name}_vert, {name}_inf, {name}_quad}};\n\n")


def pack(quads):
    """四角形ごとの絵を、幅 256 の 1 枚に詰める。戻り値: 元の位置 → 置き場所、高さ"""
    place, x, y, row = {}, 0, 0, 0
    for q in sorted(quads, key=lambda q: (-q[5], -q[4])):
        if x + q[4] > ATLAS_WIDTH:
            x, y, row = 0, y + row, 0
        place[q[6]] = y * ATLAS_WIDTH + x
        x, row = x + q[4], max(row, q[5])
    return place, y + row


def rgb(c):
    return tuple((c >> s & 31) * 255 // 31 for s in (0, 5, 10))


def brightness(level):
    """明るさ 0〜15。8 でテクスチャのままの色"""
    return 1 + (level - 8) * .055


def make_colors(texels):
    """テクスチャを 256 色に減らし、「明るさ x テクスチャの色 → 画面のパレット番号」の表を作る"""
    def reduced(pixels, count):
        im = Image.new("RGB", (len(pixels), 1))
        im.putdata(pixels)
        im = im.quantize(count, Image.Quantize.MEDIANCUT, kmeans=4, dither=Image.Dither.NONE)
        p = im.getpalette()
        return im.tobytes(), [tuple(p[i * 3:i * 3 + 3]) for i in range(len(p) // 3)]

    def lit(c, level):
        return tuple(min(255, round(v * brightness(level))) for v in c)

    index, base = reduced([rgb(t) for t in texels], 256)
    _, screen = reduced([lit(base[i], level) for i in index[::5] for level in range(3, 16)], 256 - PALETTE_FIRST)
    screen = [tuple(round(v * 31 / 255) for v in c) for c in screen]

    def nearest(c):
        w = [v * 31 / 255 for v in c]
        return min(range(len(screen)), key=lambda i: 3 * (screen[i][0] - w[0]) ** 2 + 6 * (screen[i][1] - w[1]) ** 2 + (screen[i][2] - w[2]) ** 2)

    base += [(0, 0, 0)] * (256 - len(base))
    # SH-2 の mov.b は符号付きで読むので、色番号 -128〜127 の順に並べる (src/span.S は 128 番目を起点に引く)
    table = [PALETTE_FIRST + nearest(lit(base[i ^ 128], level)) for level in range(16) for i in range(256)]
    return index, table, [r | g << 5 | b << 10 for r, g, b in screen]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("glb", nargs="?", default="C:/apps/DX12_Hero/assets/hero.glb")
    ap.add_argument("--tris", type=int, default=700, help="勇者の目標ポリゴン数 (三角形)")
    ap.add_argument("--shadow-tris", type=int, default=260, help="影用モデルの目標ポリゴン数 (三角形)")
    ap.add_argument("--density", type=float, default=100, help="テクスチャの細かさ (テクセル/m)")
    ap.add_argument("--cape-weight", type=float, default=6e-5, help="マントの分割の残しやすさ")
    ap.add_argument("--shadow-cape-weight", type=float, default=0.3, help="同、影用モデル")
    ap.add_argument("--gcc", default="C:/32X_Toolchain/msys64/mingw64/bin/gcc.exe")
    args = ap.parse_args()

    BUILD.mkdir(exist_ok=True)
    env = dict(os.environ, PATH=f"{Path(args.gcc).parent}{os.pathsep}{os.environ['PATH']}")
    tool = BUILD / "reduce.exe"
    subprocess.run([args.gcc, "-O2", "-Wall", "-Wextra", "-o", str(tool), str(ROOT / "tools/reduce.c"), "-lm"], check=True, env=env)

    glb = Glb(args.glb)
    j = glb.json
    nodes = j["nodes"]
    joints = j["skins"][0]["joints"]
    parent = {c: i for i, n in enumerate(nodes) for c in n.get("children", ())}

    def depth(n):
        return 0 if n not in parent else 1 + depth(parent[n])

    order = sorted(range(len(joints)), key=lambda b: depth(joints[b]))   # 親が先に来る順
    where = {joints[b]: k for k, b in enumerate(order)}                  # ノード → 新しいボーン番号
    remap = bytes(where[joints[b]] if b < len(joints) else 0 for b in range(256))
    names = [nodes[joints[b]]["name"] for b in order]

    # ---- 形とテクスチャ ----
    prim = j["meshes"][0]["primitives"][0]
    at = prim["attributes"]
    mat = j["materials"][prim["material"]]
    base = glb.image(mat["pbrMetallicRoughness"]["baseColorTexture"]).resize((2048, 2048), Image.BOX)
    orm = glb.image(mat["pbrMetallicRoughness"]["metallicRoughnessTexture"]).resize((2048, 2048), Image.BOX)
    nv = j["accessors"][at["POSITION"]]["count"]
    nf = j["accessors"][prim["indices"]]["count"] // 3
    with open(BUILD / "source.bin", "wb") as f:
        f.write(struct.pack("<8i", nv, nf, 2048, 2048, len(joints), 0, 0, 0))
        f.write(struct.pack(f"<{len(names)}i", *map(kind, names)))
        for key in ("POSITION", "NORMAL", "TEXCOORD_0"):
            f.write(glb.raw(at[key]))
        f.write(glb.raw(at["JOINTS_0"]).translate(remap))
        f.write(glb.raw(at["WEIGHTS_0"]))
        f.write(glb.raw(prim["indices"]))
        f.write(base.tobytes())
        f.write(orm.tobytes())

    def reduce(name, tris, density, cape_weight):
        out = BUILD / f"{name}.bin"
        subprocess.run([str(tool), str(BUILD / "source.bin"), str(out), str(tris), str(density), str(cape_weight)], check=True)
        return read_mesh(out)

    hero = reduce("hero", args.tris, args.density, args.cape_weight)
    shadow = reduce("shadow", args.shadow_tris, 0, args.shadow_cape_weight)      # 影は形だけ

    inverse = glb.values(j["skins"][0]["inverseBindMatrices"])
    out = ["/* tools/convert.py が作ったファイル。直接書き換えないこと */\n#include \"hero_data.h\"\n\n"]
    place, rows_used = pack(hero[1])
    index, table, palette = make_colors(hero[2])
    atlas = bytearray(ATLAS_WIDTH * rows_used)
    for q in hero[1]:
        for y in range(q[5]):
            o = place[q[6]] + y * ATLAS_WIDTH
            atlas[o:o + q[4]] = index[q[6] + y * q[4]:q[6] + (y + 1) * q[4]]
    out.append(emit_mesh("hero_mesh", hero, inverse, order, names, place))
    out.append(emit_mesh("shadow_mesh", shadow, inverse, order, names))
    out.append(f"const unsigned char hero_texels[] = {{\n{lines(list(map(str, atlas)), 64)}\n}};\n\n")
    out.append(f"const unsigned char hero_shades[16 * 256] = {{\n{lines(list(map(str, table)), 64)}\n}};\n\n")
    palette += [0] * (256 - PALETTE_FIRST - len(palette))
    out.append(f"const unsigned short hero_palette[256 - HERO_PALETTE_FIRST] = {{\n{lines(list(map(str, palette)), 16)}\n}};\n\n")

    # ---- ボーン ----
    bones = []
    for b in order:
        n = nodes[joints[b]]
        if any(abs(s - 1) > 1e-3 for s in n.get("scale", (1, 1, 1))):
            raise SystemExit("拡大縮小のあるボーンには対応していません")
        t = [fx(x * UNIT) for x in n.get("translation", (0, 0, 0))]
        m = ",".join("{%d,%d,%d,%d}" % (fx(r[0]), fx(r[1]), fx(r[2]), fx(r[3] * UNIT)) for r in rows(inverse[b]))
        bones.append('{"%s",%d,{%d,%d,%d},{{%s}}}' % (n["name"], where.get(parent.get(joints[b]), -1), *t, m))
    out.append(f"const model_bone hero_bones[HERO_BONES] = {{\n{lines(bones, 1)}\n}};\n\n")

    # ---- 動き: 24fps のコマにそろえる。回転は 16bit、移動は腰だけ ----
    table = []
    for name in CLIPS:
        a = next(x for x in j["animations"] if x["name"] == name)
        tracks = {}
        for ch in a["channels"]:
            s = a["samplers"][ch["sampler"]]
            tracks[ch["target"]["node"], ch["target"]["path"]] = (
                glb.values(s["input"]), glb.values(s["output"]), s.get("interpolation") == "STEP")
        start = min(t[0][0][0] for t in tracks.values())
        end = max(t[0][-1][0] for t in tracks.values())
        frames = round((end - start) * FPS) + 1
        body = []
        for k in range(frames):
            t = start + k / FPS
            hip = tracks[joints[order[0]], "translation"]
            p = [fx(x * UNIT) for x in sample(hip[0], hip[1], t, hip[2])]
            q = []
            for b in order:
                r = tracks.get((joints[b], "rotation"))
                x = sample(r[0], r[1], t, r[2]) if r else nodes[joints[b]].get("rotation", (0, 0, 0, 1))
                q.append("{%d,%d,%d,%d}" % tuple(round(c * 32767) for c in x))
            body.append("{{%d,%d,%d},{%s}}" % (*p, ",".join(q)))
        out.append(f"static const model_frame clip_{name}[] ROM_DATA = {{\n{lines(body, 1)}\n}};\n")
        table.append(f"{{{frames}, clip_{name}}}")
    out.append(f"const model_clip hero_clips[] = {{{', '.join(table)}}};\n\n")

    sines = [str(fx(math.sin(i * math.pi / 512))) for i in range(1024 + 256)]
    out.append(f"const int sine_table[1024 + 256] = {{\n{lines(sines, 16)}\n}};\n")
    text = "".join(out)
    (ROOT / "src/hero_data.c").write_text(text, encoding="utf-8", newline="\n")
    print(f"hero_data.c {len(text):,} bytes / bones {len(order)} / original {nf:,} tris / atlas {ATLAS_WIDTH}x{rows_used} ({len(hero[2]) * 100 // len(atlas)}% used)")


if __name__ == "__main__":
    main()
