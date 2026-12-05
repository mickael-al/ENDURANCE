#!/usr/bin/env python3
"""Check meteor spatial-audio assumptions against a real OpenAL Soft mixer.

Requires the OpenAL Soft shared library (ALC_SOFT_loopback), no audio device or
Python packages. This validates rendered audio, not subjective sound design.
The engine already exposes the corresponding source velocity/loop/relative APIs.
"""
import array
import ctypes as C
import ctypes.util
import json
import math
import os

os.environ.setdefault("ALSOFT_DRIVERS", "null")
library = ctypes.util.find_library("openal")
if not library:
    raise SystemExit("OpenAL Soft shared library is required for this check")
al = C.CDLL(library)


def bind(name, result, *arguments):
    function = getattr(al, name)
    function.restype = result
    function.argtypes = arguments
    return function


uint = C.c_uint
integer = C.c_int
real = C.c_float
pointer = C.c_void_p
bind("alcGetProcAddress", pointer, pointer, C.c_char_p)
bind("alcCreateContext", pointer, pointer, C.POINTER(integer))
bind("alcMakeContextCurrent", integer, pointer)
bind("alcDestroyContext", None, pointer)
bind("alcCloseDevice", integer, pointer)
bind("alGenBuffers", None, integer, C.POINTER(uint))
bind("alDeleteBuffers", None, integer, C.POINTER(uint))
bind("alBufferData", None, uint, integer, pointer, integer, integer)
bind("alGenSources", None, integer, C.POINTER(uint))
bind("alDeleteSources", None, integer, C.POINTER(uint))
bind("alSourcef", None, uint, integer, real)
bind("alSource3f", None, uint, integer, real, real, real)
bind("alSourcei", None, uint, integer, integer)
bind("alSourcePlay", None, uint)
bind("alSourceStop", None, uint)
bind("alGetSourcei", None, uint, integer, C.POINTER(integer))
bind("alListener3f", None, integer, real, real, real)
bind("alDistanceModel", None, integer)
bind("alGetError", integer)


def extension(name, result, *arguments):
    address = al.alcGetProcAddress(None, name.encode())
    if not address:
        raise SystemExit("OpenAL Soft ALC_SOFT_loopback is required")
    return C.CFUNCTYPE(result, *arguments)(address)


open_loopback = extension("alcLoopbackOpenDeviceSOFT", pointer, C.c_char_p)
render_samples = extension("alcRenderSamplesSOFT", None, pointer, pointer, integer)
rate = 48000
frequency = 440.0
device = open_loopback(None)
if not device:
    raise SystemExit("Cannot open OpenAL Soft loopback device")
# ALC_FREQUENCY, ALC_FORMAT_CHANNELS_SOFT/STEREO, ALC_FORMAT_TYPE_SOFT/FLOAT.
attributes = (integer * 7)(0x1007, rate, 0x1990, 0x1501, 0x1991, 0x1406, 0)
context = al.alcCreateContext(device, attributes)
if not context or not al.alcMakeContextCurrent(context):
    al.alcCloseDevice(device)
    raise SystemExit("Cannot create OpenAL Soft loopback context")

buffer = uint()
source = uint()
try:
    pcm = array.array("h", (int(12000 * math.sin(2 * math.pi * frequency * i / rate))
                           for i in range(rate // 10)))
    data = (C.c_char * len(pcm.tobytes())).from_buffer_copy(pcm.tobytes())
    al.alGenBuffers(1, C.byref(buffer))
    al.alBufferData(buffer, 0x1101, data, len(data), rate)  # AL_FORMAT_MONO16
    al.alGenSources(1, C.byref(source))
    al.alSourcei(source, 0x1009, buffer.value)  # AL_BUFFER
    al.alSourcei(source, 0x1007, 1)  # AL_LOOPING
    al.alSourcef(source, 0x1021, 0.0)  # AL_ROLLOFF_FACTOR: app owns attenuation
    al.alSourcef(source, 0x1023, 100000.0)  # AL_MAX_DISTANCE

    def render(position=(0, 0, -1000), velocity=(0, 0, 0), relative=True,
               listener_position=(0, 0, 0), listener_velocity=(0, 0, 0),
               model=0, gain=1.0):
        al.alSourceStop(source)
        al.alSourcei(source, 0x202, int(relative))  # AL_SOURCE_RELATIVE
        al.alSource3f(source, 0x1004, *position)  # AL_POSITION
        al.alSource3f(source, 0x1006, *velocity)  # AL_VELOCITY
        al.alSourcef(source, 0x100A, gain)  # AL_GAIN
        al.alListener3f(0x1004, *listener_position)
        al.alListener3f(0x1006, *listener_velocity)
        al.alDistanceModel(model)
        al.alSourcePlay(source)
        # Render well beyond the 0.1 s mono buffer, also testing actual looping.
        frames = rate
        samples = (real * (2 * frames))()
        render_samples(device, samples, frames)
        state = integer()
        al.alGetSourcei(source, 0x1010, C.byref(state))  # AL_SOURCE_STATE
        assert state.value == 0x1012, "loop stopped at the buffer's end"
        assert al.alGetError() == 0, "OpenAL error in meteor-source configuration"
        # Ignore the first 0.1 s of mixer gain/panning ramps and filter history.
        left = list(samples)[rate // 5::2]
        right = list(samples)[rate // 5 + 1::2]
        mono = [(a + b) * .5 for a, b in zip(left, right)]
        crossings = sum(a <= 0 < b for a, b in zip(mono, mono[1:]))
        measured = crossings * rate / len(mono)
        rms = lambda channel: math.sqrt(sum(x * x for x in channel) / len(channel))
        return measured, rms(left), rms(right)

    baseline = render()
    approaching = render(velocity=(0, 0, 90))
    receding = render(velocity=(0, 0, -90))
    assert abs(baseline[0] - frequency) < 2
    assert abs(approaching[0] - frequency * 343.3 / (343.3 - 90)) < 3
    assert abs(receding[0] - frequency * 343.3 / (343.3 + 90)) < 3

    # Head-relative velocities are relative to the listener. The mixer adds
    # listener velocity internally; this must match an absolute source exactly.
    relative = render(velocity=(0, 0, 90), listener_position=(1000, 0, 500),
                      listener_velocity=(0, 0, 20))
    absolute = render(position=(1000, 0, -500), velocity=(0, 0, 110), relative=False,
                      listener_position=(1000, 0, 500), listener_velocity=(0, 0, 20))
    assert abs(relative[0] - absolute[0]) < 2, "relative velocity double-counts listener movement"

    # With rolloff zero, native attenuation must not change the app's envelope
    # regardless of the scene-wide distance model or source distance.
    levels = []
    for model in (0, 0xD002, 0xD004, 0xD006):  # NONE, inverse/linear/exponent clamped
        for distance in (10, 10000):
            measured = render(position=(0, 0, -distance), model=model)
            levels.append(measured[1])
    assert max(levels) - min(levels) < baseline[1] * .01
    silent = render(gain=0)
    assert silent[1] < 1e-6 and silent[2] < 1e-6, "app's range cutoff is not silent"

    left = render(position=(-100, 0, -100))
    right = render(position=(100, 0, -100))
    assert left[1] > left[2] * 1.5 and right[2] > right[1] * 1.5, "mono source did not pan"
    assert abs(left[1] - right[2]) < left[1] * .01
    print(json.dumps({"backend": "OpenAL Soft loopback", "mono_loop": True,
                      "frequency_hz": {"stationary": baseline[0], "approaching": approaching[0],
                                       "receding": receding[0]},
                      "listener_relative_velocity": True, "stereo_panning": True,
                      "manual_attenuation_independent_of_global_model": True,
                      "zero_gain_silent": True}, indent=2))
finally:
    if source.value:
        al.alSourceStop(source)
        al.alDeleteSources(1, C.byref(source))
    if buffer.value:
        al.alDeleteBuffers(1, C.byref(buffer))
    al.alcMakeContextCurrent(None)
    al.alcDestroyContext(context)
    al.alcCloseDevice(device)
