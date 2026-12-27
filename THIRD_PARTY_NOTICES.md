# Third-party notices

## TRAWindowed

The D3D9 proxy wrapper shape in `src/proxy/` follows
[TRAWindowed](https://github.com/chreden/trawindowed) by chreden.

MIT License

Copyright (c) 2018 chreden

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## DXVK (`dxvk-hrvr/`)

A fork of [DXVK](https://github.com/doitsujin/dxvk) 3.1 with a D3D9 VR
interop extension (`src/d3d9/d3d9_vr.*`). zlib/libpng licence; see
`dxvk-hrvr/LICENSE`. Only in the version for the original game. Its bundled headers and subprojects keep their own
licences in their folders.

## OpenVR (`third_party/openvr/`)

`openvr.h` and the 32-bit and 64-bit `openvr_api.dll` from Valve's
[OpenVR SDK](https://github.com/ValveSoftware/openvr). BSD 3-Clause licence;
see `third_party/openvr/LICENSE`. Used when OpenXR is not available.

## OpenXR SDK (`third_party/openxr/`)

Headers and the 32-bit and 64-bit loader (`openxr_loader.dll`, built unmodified) from
the Khronos [OpenXR-SDK-Source](https://github.com/KhronosGroup/OpenXR-SDK-Source),
release 1.1.63. Apache 2.0 licence (the loader bundles jsoncpp, MIT / public
domain); see `third_party/openxr/LICENSE` and `third_party/openxr/COPYING.adoc`.

## Dear ImGui (`third_party/imgui/`)

[Dear ImGui](https://github.com/ocornut/imgui) 1.91.8 by Omar Cornut and
contributors, unmodified, with its Direct3D 9 backend (Redux draws it with its own code): the settings menu. MIT
licence; see `third_party/imgui/LICENSE.txt`.
