"""Voice chat settings: what is saved, what the game receives, and the list of microphones.
Everybody hears the others. Only the own microphone is a setting."""
import ctypes
import math
import re
from pathlib import Path

DEFAULT, NONE = '', 'none'   # microphone: the system's default, or none at all (what the game receives while it is off)
LIBRARY = Path(__file__).resolve().parents[1] / 'gow3_pc/out/SDL3.dll'
_AUDIO, _FLOAT, _DEFAULT_RECORDING = 0x10, 0x8120, 0xFFFFFFFE


def is_monitor(name):
    """Linux offers what the speakers play as a recording device, also to Wine, and without a microphone it is even
    the default one. It would send the PC's own sound to everybody. The name is never translated. Wine puts it in
    brackets: "Microphone (Monitor of ...)". A real microphone may have "Monitor" elsewhere in its name."""
    return re.search(r'(^|\()Monitor (Source )?of ', name) is not None


def speakers(name, everything):
    """Whether this recording device is only the sound of the speakers. Wine's own default entry, "Microphone
    (PulseAudio Input)", hides what is behind it: when every other device is a monitor, this one is too."""
    if is_monitor(name):
        return True
    others = [other for other in everything if 'PulseAudio Input' not in other]
    return 'PulseAudio Input' in name and bool(others) and all(map(is_monitor, others))


def not_connected(microphones, name, names):
    """Whether nobody would hear this player: the chosen microphone is not there, or the system's default one is only
    the sound of the speakers. names: what microphones.names() gave, None if it could not be asked."""
    if name == DEFAULT:
        return names is not None and getattr(microphones, 'default_is_monitor', lambda: False)()
    return names is not None and name not in names


def preferences(config):
    """Only an actual True uses the microphone. Everybody else, old settings included, only listens."""
    microphone, on = config.get('voice_microphone', DEFAULT), config.get('voice_chat')
    if microphone == NONE:   # "only listen" in the first test version: now that is what off means
        microphone, on = DEFAULT, False
    # Only control characters are refused. Device names may contain special spaces and the like.
    if not isinstance(microphone, str) or len(microphone) > 256 or any(c < ' ' or c == '\x7f' for c in microphone):
        microphone = DEFAULT
    return {'on': on is True, 'microphone': microphone, 'radio': config.get('voice_radio') is True}


def microphone_on(config):
    """Whether this player has turned the own microphone on. Then nobody needs to ask."""
    return preferences(config)['on']


def choice(use_microphone, microphone=DEFAULT):
    """The settings to change for an answer to "Use my microphone?". Saves nothing. The welcome window asks once.
    Until a True from here or from the Voice chat tab is saved, no microphone is ever opened."""
    if not use_microphone:
        return {'voice_chat': False}
    return {'voice_chat': True, 'voice_microphone': microphone}


def environment(config):
    """Always complete, so that nothing is inherited from the launcher's own environment.
    voice_hear has no switch: a way out for support, if voice itself causes trouble on a PC."""
    saved = preferences(config)
    return {'GOW3_VOICE': '0' if config.get('voice_hear') is False else '1',
            'GOW3_VOICE_MIC': (saved['microphone'] or 'default') if saved['on'] else NONE,
            'GOW3_VOICE_RADIO': '1' if saved['on'] and saved['radio'] else '0'}


class _Spec(ctypes.Structure):
    _fields_ = [('format', ctypes.c_uint32), ('channels', ctypes.c_int), ('freq', ctypes.c_int)]


class Microphones:
    """The game's own sound library, so that both see the same device names.
    names() opens no microphone. Only start() does, for the level display."""
    def __init__(self, library=None):
        self.sdl = self.stream = None
        self.path = Path(library or LIBRARY)

    def _load(self):
        if self.sdl is None:
            sdl = ctypes.CDLL(str(self.path))
            pointer = ctypes.c_void_p
            for name, result, arguments in (
                    ('SDL_InitSubSystem', ctypes.c_bool, [ctypes.c_uint32]),
                    ('SDL_QuitSubSystem', None, [ctypes.c_uint32]),
                    ('SDL_GetAudioRecordingDevices', ctypes.POINTER(ctypes.c_uint32), [ctypes.POINTER(ctypes.c_int)]),
                    ('SDL_GetAudioDeviceName', ctypes.c_char_p, [ctypes.c_uint32]),
                    ('SDL_free', None, [pointer]),
                    ('SDL_OpenAudioDeviceStream', pointer, [ctypes.c_uint32, ctypes.POINTER(_Spec), pointer, pointer]),
                    ('SDL_ResumeAudioStreamDevice', ctypes.c_bool, [pointer]),
                    ('SDL_GetAudioStreamData', ctypes.c_int, [pointer, pointer, ctypes.c_int]),
                    ('SDL_DestroyAudioStream', None, [pointer])):
                function = getattr(sdl, name)
                function.restype, function.argtypes = result, arguments
            if not sdl.SDL_InitSubSystem(_AUDIO):
                raise OSError('No sound system')
            self.sdl = sdl
        return self.sdl

    def _devices(self):
        sdl, count = self._load(), ctypes.c_int()
        found = sdl.SDL_GetAudioRecordingDevices(ctypes.byref(count))
        if not found:
            return []
        try:
            return [(found[i], (sdl.SDL_GetAudioDeviceName(found[i]) or b'').decode('utf-8', 'replace'))
                    for i in range(count.value)]
        finally:
            sdl.SDL_free(found)

    def names(self):
        """Device names without repeats, or None when the sound system cannot be asked."""
        try:
            everything = [name for _, name in self._devices() if name]
            return list(dict.fromkeys(name for name in everything if not speakers(name, everything)))
        except (OSError, AttributeError):
            return None

    def default_is_monitor(self):
        try:
            name = (self._load().SDL_GetAudioDeviceName(_DEFAULT_RECORDING) or b'').decode('utf-8', 'replace')
            return speakers(name, [other for _, other in self._devices() if other])
        except (OSError, AttributeError):
            return False

    def start(self, name=DEFAULT, rate=8000):
        self.stop()
        try:
            self._load()
            found = self._devices()
            device = _DEFAULT_RECORDING if name == DEFAULT else next((n for n, known in found if known == name), None)
            if device is None or (self.default_is_monitor() if name == DEFAULT else speakers(name, [other for _, other in found if other])):   # not connected. Nobody said yes to another one, or to the PC's own sound
                return False
            self.stream = self.sdl.SDL_OpenAudioDeviceStream(device, ctypes.byref(_Spec(_FLOAT, 1, rate)), None, None)
            if self.stream and not self.sdl.SDL_ResumeAudioStreamDevice(self.stream):
                self.stop()
        except (OSError, AttributeError):
            self.stream = None
        return bool(self.stream)

    def level(self):
        """Loudness since the last call, 0 to 1 on a scale from -60 dB to full. None: nothing arrived yet."""
        if not self.stream:
            return None
        block, total, count = (ctypes.c_float * 2048)(), 0.0, 0
        for _ in range(8):   # bounded: at most two seconds of sound
            size = self.sdl.SDL_GetAudioStreamData(self.stream, block, ctypes.sizeof(block))
            if size <= 0:
                break
            total += sum(value * value for value in block[:size // 4])
            count += size // 4
        if not count:
            return None
        return max(0.0, min(1.0, 1 + 10 * math.log10(max(total / count, 1e-6)) / 60))

    def stop(self):
        if self.stream:
            self.sdl.SDL_DestroyAudioStream(self.stream)
        self.stream = None

    def close(self):
        self.stop()
        if self.sdl is not None:
            self.sdl.SDL_QuitSubSystem(_AUDIO)
        self.sdl = None
# Stragglers Online changes on 2026-12-26. See CHANGES.md.
