"""PicoDrive の libretro コアを使う結合テスト (実機の BIOS は使わない)。

使い方: python tools/smoke_picodrive.py path/to/picodrive_libretro.dll
"""
import ctypes as c
from pathlib import Path
import struct
import subprocess
import sys
import zlib

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build' / 'picodrive-smoke'
OUT.mkdir(parents=True, exist_ok=True)
CORE = c.CDLL(str(Path(sys.argv[1]).resolve()))
CB = c.CFUNCTYPE

class Descriptor(c.Structure):
    _fields_ = [('flags', c.c_uint64), ('ptr', c.c_void_p),
                ('offset', c.c_size_t), ('start', c.c_size_t),
                ('select', c.c_size_t), ('disconnect', c.c_size_t),
                ('length', c.c_size_t), ('name', c.c_char_p)]

class MemoryMap(c.Structure):
    _fields_ = [('descriptors', c.POINTER(Descriptor)), ('count', c.c_uint)]

class Game(c.Structure):
    _fields_ = [('path', c.c_char_p), ('data', c.c_void_p),
                ('size', c.c_size_t), ('meta', c.c_char_p)]

maps = {}
pixels = b''
width = height = pitch = 0
pixel_format = 0
buttons = set()
directory = str(OUT).encode()

@CB(c.c_bool, c.c_uint, c.c_void_p)
def environment(command, data):
    global pixel_format
    command &= ~0x10000  # experimental flag
    if command in (9, 30, 31):  # system/assets/save directories, deliberately empty
        c.cast(data, c.POINTER(c.c_char_p))[0] = directory
        return True
    if command == 10:
        pixel_format = c.cast(data, c.POINTER(c.c_int))[0]
        return pixel_format in (0, 1, 2)
    if command == 36:
        memory = c.cast(data, c.POINTER(MemoryMap)).contents
        for i in range(memory.count):
            d = memory.descriptors[i]
            maps[d.start] = (d.ptr + d.offset if d.ptr else 0, d.length)
        return True
    if command == 3:  # can duplicate video frames
        c.cast(data, c.POINTER(c.c_bool))[0] = True
        return True
    if command == 17:  # variable update
        c.cast(data, c.POINTER(c.c_bool))[0] = False
        return True
    return command in (11, 16, 18, 35)  # input descriptions/options/controller info

@CB(None, c.c_void_p, c.c_uint, c.c_uint, c.c_size_t)
def video(data, w, h, stride):
    global pixels, width, height, pitch
    if data:
        width, height, pitch = w, h, stride
        pixels = c.string_at(data, h * stride)

@CB(None, c.c_int16, c.c_int16)
def audio(left, right):
    pass

@CB(c.c_size_t, c.c_void_p, c.c_size_t)
def audio_batch(data, frames):
    return frames

@CB(None)
def poll():
    pass

@CB(c.c_int16, c.c_uint, c.c_uint, c.c_uint, c.c_uint)
def input_state(port, device, index, button):
    return int(port == 0 and device == 1 and button in buttons)

for name, callback in [('environment', environment), ('video_refresh', video),
                       ('audio_sample', audio), ('audio_sample_batch', audio_batch),
                       ('input_poll', poll), ('input_state', input_state)]:
    fn = getattr(CORE, 'retro_set_' + name)
    fn.argtypes = [type(callback)]
    fn(callback)
CORE.retro_init()
CORE.retro_load_game.argtypes = [c.POINTER(Game)]
CORE.retro_load_game.restype = c.c_bool
ROM = ROOT / 'build' / 'hero.32x'
path = str(ROM).encode()
rom = ROM.read_bytes()
assert len(rom) == 0x80000
buffer = c.create_string_buffer(rom)
game = Game(path, c.cast(buffer, c.c_void_p), len(rom), None)
assert CORE.retro_load_game(c.byref(game)), 'ROM load failed'
nm = subprocess.check_output([
    'C:/32X_Toolchain/sh2/bin/sh-elf-nm.exe', str(ROOT / 'build/hero.elf')], text=True)
state = int(next(line.split()[0] for line in nm.splitlines()
                 if line.endswith(' _app_state')), 16)

def frame(count=1, pad=()):
    global buttons
    buttons = set(pad)
    for _ in range(count):
        CORE.retro_run()

def value(offset):
    address, length = maps[0x06000000]
    pos = state - 0x06000000 + offset
    assert address and 0 <= pos <= length - 4
    a, b = struct.unpack('<HH', c.string_at(address + pos, 4))
    return c.c_int32((a << 16) | b).value

# src/main.c の app_state の並び
FIELDS = ('frames', 'fps', 'clip', 'wind', 'wind_angle', 'physics', 'demo', 'yaw', 'camera_yaw', 'distance', 'triangles', 'tail')

def get(name):
    return value(FIELDS.index(name) * 4)

# libretro のボタン番号
A, B, C, START, UP, DOWN, LEFT, RIGHT = 1, 0, 8, 3, 4, 5, 6, 7

def pixel(row, col):
    """5 ビットずつの (r, g, b)"""
    if pixel_format == 1:
        v = struct.unpack_from('<I', pixels, row*pitch+col*4)[0]
        return v >> 19 & 31, v >> 11 & 31, v >> 3 & 31
    v = struct.unpack_from('<H', pixels, row*pitch+col*2)[0]
    if pixel_format == 2:
        return v >> 11, v >> 6 & 31, v & 31
    return v >> 10 & 31, v >> 5 & 31, v & 31

def save(name):
    """画面を PNG で保存する"""
    raw = bytearray()
    for row in range(height):
        raw.append(0)
        for col in range(width):
            raw.extend(v * 255 // 31 for v in pixel(row, col))
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    (OUT/f'{name}.png').write_bytes(b'\x89PNG\r\n\x1a\n' +
        chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)) +
        chunk(b'IDAT', zlib.compress(bytes(raw))) + chunk(b'IEND', b''))

# ---- ここからテスト
UNIT = 16 * 65536       # 1m
TURN = 65536            # 1 周

def press(button, hold=()):
    if hold:
        frame(10, hold)
    frame(10, (*hold, button))
    frame(10, hold)
    frame(10)

def hold(count, *pad):
    frame(count, pad)
    frame(10)

def seconds(s):
    frame(round(s * 60))

def tail():
    return get('tail') / UNIT

def check(what, ok, detail=''):
    print(f'  {"ok  " if ok else "FAIL"} {what} {detail}')
    assert ok, what

def not_background():
    """中央付近で、床や影 (灰色) ではない色のピクセル数 = 勇者"""
    return sum(max(p) - min(p) > 6 for row in range(30, 195) for col in range(60, 260) for p in (pixel(row, col),))

try:
    for _ in range(600):
        frame()
        if 0x06000000 in maps and get('frames') > 0:
            break
    check('boot', get('frames') > 0)
    seconds(1)
    check('starts in demo with physics on', get('demo') == 1 and get('physics') == 1)
    check('hero is visible', not_background() > 1500, f'{not_background()} colored pixels')

    print('demo (1 loop):')
    first, low, tails = get('frames'), 99, []
    for t in range(36):
        before = get('frames')
        seconds(1)
        low = min(low, get('frames') - before)
        tails.append(tail())
        if t in (6, 10, 20, 24):
            save(f'demo{t}')
        assert not_background() > 1000, 'The hero disappeared'
    fps = (get('frames') - first) / 36
    check('speed', low >= 15, f'min {low} / average {fps:.1f} fps')
    check('cape reacts to the demo', max(tails) - min(tails) > .3, f'tail {min(tails):.2f}..{max(tails):.2f} m')

    print('controls:')
    press(A)
    check('any button leaves the demo', get('demo') == 0)
    check('A: wave', get('clip') == 1)
    seconds(4)
    check('back to idle after the wave', get('clip') == 0)
    while get('wind') != 0:
        press(B)
    seconds(5)
    still = tail()
    yaw = get('yaw')
    press(DOWN)
    seconds(.5)
    check('DOWN: turn around', get('yaw') - yaw == TURN // 2)
    seconds(4)
    yaw = get('yaw')
    hold(30, RIGHT)
    check('RIGHT: turn', get('yaw') > yaw)
    hold(60, LEFT)
    check('LEFT: turn', get('yaw') < yaw)
    press(UP)
    check('UP: walk', get('clip') == 2)
    seconds(4)
    check('cape trails while walking', tail() > still + .02, f'{still:.2f} -> {tail():.2f} m')
    save('walk')
    press(UP)
    check('UP: stop', get('clip') == 0)
    seconds(4)
    for _ in range(9):          # 風を、勇者の正面から吹く向きに合わせる
        if abs((get('wind_angle') - get('yaw') - TURN // 2 + TURN // 2) % TURN - TURN // 2) <= TURN // 16:
            break
        press(B, (C,))
    check('C + B: wind direction', abs((get('wind_angle') - get('yaw')) % TURN - TURN // 2) <= TURN // 16)
    for wind in (1, 2, 3):
        press(B)
        check(f'B: wind {wind}', get('wind') == wind)
    seconds(4)
    check('strong wind blows the cape back', tail() > still + .2, f'{still:.2f} -> {tail():.2f} m')
    save('wind')
    camera = get('camera_yaw')
    hold(60, C, RIGHT)
    check('C + RIGHT: camera', get('camera_yaw') > camera)
    hold(60, C, LEFT)
    far = get('distance')
    hold(120, C, UP)
    check('C + UP: zoom in', get('distance') < far)
    for i in range(4):
        save(f'close{i}')
        hold(45, C, RIGHT)
    hold(180, C, DOWN)
    check('C + DOWN: zoom out', get('distance') == round(5.5 * UNIT))
    hold(40, C, UP)
    press(A, (C,))
    check('C + A: physics off', get('physics') == 0)
    save('off')
    press(A, (C,))
    check('C + A: physics on', get('physics') == 1)
    press(START)
    check('START: demo', get('demo') == 1)
    print(f'PASS: PicoDrive without console BIOS ({width}x{height})')
finally:
    CORE.retro_unload_game()
    CORE.retro_deinit()
