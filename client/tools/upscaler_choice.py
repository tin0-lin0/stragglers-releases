"""Which upscaler a run uses, and the size the game then draws at (upscaler and preset in tlou.ini).

The hooks and the sizes come from ravencaio/tlou-remastered-pc 594b51f, its split of the render
target memory from 04f6e43. The renderer's upscaler (TemporalUpscaler, from the GOW3 port) needs
to know this game's frame:
  - the camera: the motion blur's velocity pass, ps dbdfaf50. Its constants give view = z (c0 u +
    c2, c1 v + c3), z = c9 / (depth - c8), and rows c12..c23 lead to the previous clip x, y, w;
  - at the output size the anti-aliasing runs on the lit scene before the post processing first
    reads it (cs 8bfb95d1);
  - the post processing ends in ps 440ca07c, in a match with ps 5faa2f03 after it (glass, blood). The
    game draws its HUD and menus over that, still at the smaller size, and cs 15d34dcb (FXAA) then
    writes the picture into the display buffer. A smaller frame is upscaled before the first HUD
    draw, so the HUD is drawn at the output size (ours: upstream upscales at 15d34dcb, HUD and all).
    A movie ends in cs 562c4394, which converts the movies: without it a movie written there at a smaller size would
    leave the last picture of the game on the screen (ours, upstream has the tonemap only);
  - the sun shadow mask, ps a1f94b7c, rebuilds positions from the scene depth and gets its jitter.

Off sets nothing at all: the renderer runs as it did before these hooks. TLOU_UPSCALER_HOOKS=0
leaves them out with an upscaler too, =1 also sets them for Off (to compare both in one run).
"""
import ctypes
import os
import re
from typing import NamedTuple

NAMES = {'off': 'off', 'fsr3': 'FSR 3', 'taa': 'TAA', 'dlss': 'DLSS'}
ELSEWHERE = ('fsr4', 'fsr411', 'xess')   # upscalers of other builds that share the settings file
PRESETS = ('Native', 'Quality', 'Balanced', 'Performance', 'Ultra performance')
SCALES = (1.0, 1.5, 1.7, 2.0, 3.0)
DLSS_FILES = ('gow3_dlss.dll', 'nvngx_dlss.dll')
HOOKS = {'GOW3_VELOCITY_PS': 'dbdfaf50', 'GOW3_VELOCITY_LAYOUT': 'view_clip',
         'GOW3_UPSCALE_BEFORE_CS': '8bfb95d1', 'GOW3_FRAME_CS': '15d34dcb,562c4394',
         'GOW3_FRAME_PS': '440ca07c,5faa2f03', 'GOW3_JITTER_PS': 'a1f94b7c',
         # The characters' own motion: from the game's velocity pass, where the scene's stencil has this
         # value (ours, upstream has the camera's motion only: they smeared when close). The way of
         # the other games, over their vertices, does not know this game's passes.
         'GOW3_CHARACTER_MOTION': '0', 'GOW3_CHARACTER_STENCIL': '0x10'}


class Choice(NamedTuple):
    upscaler: str    # what runs: a key of NAMES
    preset: int
    size: tuple      # what the game draws at
    output: tuple    # what the player sees
    hooks: bool
    override: bool   # the renderer must not read the saved name itself
    notes: tuple     # lines for the log


def render_size(output, preset):
    """The smaller size the game draws at for a quality preset. None: the output size."""
    if not 0 < preset < len(SCALES):
        return None
    height = max(360, int(round(output[1] / SCALES[preset] / 2)) * 2)
    width = max(640, int(round(height * output[0] / output[1] / 16)) * 16)
    if width >= output[0] or height >= output[1]:
        return None
    return width, height


def graphics_cards():
    """The names of the graphics cards Windows knows, without starting Vulkan."""
    if os.name != 'nt':
        return []

    class Device(ctypes.Structure):
        _fields_ = [('cb', ctypes.c_uint32), ('DeviceName', ctypes.c_wchar * 32),
                    ('DeviceString', ctypes.c_wchar * 128), ('StateFlags', ctypes.c_uint32),
                    ('DeviceID', ctypes.c_wchar * 128), ('DeviceKey', ctypes.c_wchar * 128)]
    names = []
    try:
        for index in range(64):
            device = Device()
            device.cb = ctypes.sizeof(Device)
            if not ctypes.windll.user32.EnumDisplayDevicesW(None, index, ctypes.byref(device), 0):
                break
            names.append(device.DeviceString)
    except (AttributeError, OSError):
        pass
    return names


def dlss_problem(runtime, cards=None):
    """Why DLSS cannot be offered: 'files' or 'card', None when it can. The runtime checks again on
    the card the game really runs on (vk_dlss.cpp) and uses FSR 3 when that one has no DLSS."""
    if not all((runtime / name).is_file() for name in DLSS_FILES):
        return 'files'
    cards = graphics_cards() if cards is None else cards
    return None if any(re.search(r'NVIDIA.*\bRTX\b', name, re.IGNORECASE) for name in cards) else 'card'


def choose(saved, preset, output, runtime, environ=os.environ):
    """The choice for this run from the saved values. Never fails: an unknown one means off."""
    wanted = (environ.get('GOW3_UPSCALER') or saved or '').strip()
    name, notes = wanted, []
    if name == 'dlss' and not all((runtime / file).is_file() for file in DLSS_FILES):
        name = 'fsr3'
        notes.append('Upscaler: DLSS is chosen, but its files are not part of this version. FSR 3 is used instead.')
    elif name in ELSEWHERE:
        name = 'fsr3'
        notes.append(f"Upscaler: '{wanted}' is chosen, but this version does not have it. FSR 3 is used instead.")
    elif name not in NAMES:
        name = 'off'
        if wanted not in ('', 'none'):
            notes.append(f"Upscaler: '{wanted}' is not known. No upscaler is used.")
    try:
        preset = int(str(environ.get('TLOU_UPSCALER_PRESET') or preset or 0).strip())
    except ValueError:
        preset = 0
    preset = preset if 0 <= preset < len(SCALES) else 0
    switch = environ.get('TLOU_UPSCALER_HOOKS')
    on = name != 'off' and switch != '0'
    if name != 'off' and not on:
        notes.append('Upscaler: left out (TLOU_UPSCALER_HOOKS=0).')
    size = on and render_size(output, preset) or output
    # A missing name is off here. The renderer's own default would be FSR 3, and the game's menu would
    # save that as the player's choice.
    override = name != wanted and wanted != 'none'
    return Choice(name, preset, size, output, on or (switch == '1' and wanted != 'none'), override, tuple(notes))


def without_reduction(choice, size):
    """The render size could not be patched into the game: it draws at `size`, which is also shown."""
    return choice._replace(size=size, output=size, preset=0)


def environment(choice):
    """What the runtime gets. Empty for a saved Off."""
    env = {'GOW3_UPSCALER': choice.upscaler} if choice.override else {}
    if not choice.hooks:
        return env
    env.update(HOOKS, GOW3_SCENE_SIZE='{}x{}'.format(*choice.size))
    if choice.size != choice.output:
        env.update(GOW3_RENDER_RES='{}x{}'.format(*choice.size), GOW3_OUTPUT_RES='{}x{}'.format(*choice.output))
    return env


def summary(choice):
    """The log line of a run with an upscaler, None without."""
    if not choice.hooks or choice.upscaler == 'off':
        return None
    return ('Upscaler: {}, {}: the game draws {}x{}, shown at {}x{}'.format(
        NAMES[choice.upscaler], PRESETS[choice.preset], *choice.size, *choice.output))
# Stragglers Online changes on 2026-12-27. See CHANGES.md.
