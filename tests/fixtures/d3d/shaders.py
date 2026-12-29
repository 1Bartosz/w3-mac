#!/usr/bin/env python3
"""Writes the shaders of triangle.c as DXBC containers (Shader Model 5.0) into a C header.

There is no HLSL compiler on a Mac, so the instructions are put together by hand. They are:

    cbuffer C : register(b0) { float4 scale, offset; };
    void vs(float4 p : POSITION, float4 c : COLOR, out float4 o : SV_Position, out float4 oc : COLOR)
        { o = p * scale + offset; oc = c; }
    float4 ps(float4 p : SV_Position, float4 c : COLOR) : SV_Target { return c; }

Usage: shaders.py <file.h>
"""
import math
import struct
import sys


def md5_block(state, block):
    """One step of MD5 (RFC 1321) on 64 bytes."""
    shifts = ((7, 12, 17, 22), (5, 9, 14, 20), (4, 11, 16, 23), (6, 10, 15, 21))
    words = struct.unpack("<16I", block)
    a, b, c, d = state
    for i in range(64):
        if i < 16:
            f, k = (b & c) | (~b & d), i
        elif i < 32:
            f, k = (d & b) | (~d & c), (5 * i + 1) % 16
        elif i < 48:
            f, k = b ^ c ^ d, (3 * i + 5) % 16
        else:
            f, k = c ^ (b | (~d & 0xFFFFFFFF)), 7 * i % 16
        x = (a + f + int(abs(math.sin(i + 1)) * 2**32) + words[k]) & 0xFFFFFFFF
        s = shifts[i // 16][i % 4]
        a, d, c, b = d, c, b, (b + (x << s | x >> (32 - s))) & 0xFFFFFFFF
    return tuple((x + y) & 0xFFFFFFFF for x, y in zip(state, (a, b, c, d)))


def dxbc_hash(data):
    """The digest of a container: MD5 with another padding than in the RFC, from byte 20 on."""
    state = (0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476)
    bits, rest = len(data) * 8, data[len(data) & ~63:]
    for i in range(0, len(data) & ~63, 64):
        state = md5_block(state, data[i:i + 64])
    head, tail = struct.pack("<I", bits & 0xFFFFFFFF), struct.pack("<I", (bits >> 2 | 1) & 0xFFFFFFFF)
    if len(rest) >= 56:
        state = md5_block(state, (rest + b"\x80").ljust(64, b"\0"))
        state = md5_block(state, head + bytes(56) + tail)
    else:
        state = md5_block(state, head + (rest + b"\x80").ljust(56, b"\0") + tail)
    return struct.pack("<4I", *state)


def signature(elements):
    """ISGN/OSGN: (name, system value, register, mask of what is read or written)."""
    table, names = b"", b""
    base = 8 + 24 * len(elements)
    for name, system, register, used in elements:
        table += struct.pack("<6I", base + len(names), 0, system, 3, register, 0xF | used << 8)
        names += name.encode() + b"\0"
    body = struct.pack("<2I", len(elements), 8) + table + names
    return body + bytes(-len(body) % 4)


def container(inputs, outputs, kind, code):
    program = struct.pack(f"<{len(code) + 2}I", kind << 16 | 0x50, len(code) + 2, *code)
    chunks = [(b"ISGN", signature(inputs)), (b"OSGN", signature(outputs)), (b"SHEX", program)]
    offset, offsets, body = 32 + 4 * len(chunks), [], b""
    for name, data in chunks:
        offsets.append(offset + len(body))
        body += name + struct.pack("<I", len(data)) + data
    rest = struct.pack("<3I", 1, offset + len(body), len(chunks)) + struct.pack(f"<{len(chunks)}I", *offsets) + body
    return b"DXBC" + dxbc_hash(rest) + rest


IN, OUT, CB = 0x00101000, 0x00102000, 0x00208000
ALL, XYZW = 0xF2, 0xE46  # write mask and read swizzle: all components
POSITION = 1             # D3D_NAME_POSITION

VS = container(
    [("POSITION", 0, 0, 0xF), ("COLOR", 0, 1, 0xF)],
    [("SV_Position", POSITION, 0, 0), ("COLOR", 0, 1, 0)], 1,
    [0x0100086A,                                       # dcl_globalFlags refactoringAllowed
     0x04000059, CB | XYZW, 0, 2,                      # dcl_constantbuffer cb0[2], immediateIndexed
     0x0300005F, IN | ALL, 0,                          # dcl_input v0.xyzw
     0x0300005F, IN | ALL, 1,                          # dcl_input v1.xyzw
     0x04000067, OUT | ALL, 0, POSITION,               # dcl_output_siv o0.xyzw, position
     0x03000065, OUT | ALL, 1,                         # dcl_output o1.xyzw
     0x0B000032, OUT | ALL, 0, IN | XYZW, 0,           # mad o0, v0, cb0[0], cb0[1]
     CB | XYZW, 0, 0, CB | XYZW, 0, 1,
     0x05000036, OUT | ALL, 1, IN | XYZW, 1,           # mov o1, v1
     0x0100003E])                                      # ret
PS = container(
    [("SV_Position", POSITION, 0, 0), ("COLOR", 0, 1, 0xF)],
    [("SV_Target", 0, 0, 0)], 0,
    [0x0100086A,
     0x03001062, IN | ALL, 1,                          # dcl_input_ps linear v1.xyzw
     0x03000065, OUT | ALL, 0,                         # dcl_output o0.xyzw
     0x05000036, OUT | ALL, 0, IN | XYZW, 1,           # mov o0, v1
     0x0100003E])


def main():
    with open(sys.argv[1], "w") as out:
        for name, code in (("vs_code", VS), ("ps_code", PS)):
            out.write(f"static const unsigned char {name}[] = {{{','.join(map(str, code))}}};\n")


if __name__ == "__main__":
    main()
