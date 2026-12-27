# Third-Party Notices — Noxiouse Engine

This file lists the third-party libraries, SDKs, and bundled assets used by **Noxiouse** (including its Nox engine modules) along with their licenses, copyright notices, and redistribution obligations.

---

## Mandatory Attribution & Distribution Notices

### FreeType — FreeType License (FTL)
> Portions of this software are copyright © 2026 The FreeType Project (https://www.freetype.org). All rights reserved.

### NVIDIA RTX SDKs (RTXDI, Streamline / DLSS / Reflex, NRD) — NVIDIA RTX SDKs License / MIT
> This software contains source code provided by NVIDIA Corporation.

*Compliance notes:*
- **RTXDI** (`NoxCore/vendors/RTXDI`) and **DLSS / Reflex / NGX** runtime plugins are governed by the **NVIDIA RTX SDKs License** (proprietary SDK terms — NOT subject to any open-source license).
- **Commercial release notification:** Prior to commercial release of any application incorporating DLSS, Reflex, or NGX, notify NVIDIA at https://developer.nvidia.com/sw-notification (per Supplement Section 4 of the NVIDIA RTX SDKs License).
- **NVIDIA Nsight Perf SDK (`sl.nvperf.dll`)** is governed by a separate proprietary SDK license and is **excluded** from build outputs and packaged games (`NoxEditor/CMakeLists.txt` & `GamePackager.cpp`).
- When shipping Streamline plugins (`sl.*.dll`, `nvngx_dlss*.dll`), retain `nvngx_dlss.license.txt`, `nis.license.txt`, `reflex.license.txt`, and `STREAMLINE_3RD_PARTY_LICENSES.md`.

### Steam Audio & Intel IPP — Apache License 2.0 + Intel Simplified Software License
Copyright (c) Valve Corporation.  
*Compliance note:* The Steam Audio runtime (`phonon.dll`) bundles Intel Integrated Performance Primitives (IPP) under the *Intel Simplified Software License (October 2022)* (binary-only redistribution permitted without modification; no reverse engineering; notice must be reproduced) as well as FFTS (BSD-3-Clause) and PFFFT (BSD-style). `STEAMAUDIO_THIRDPARTY.md` is deployed alongside binaries and packaged games.

### DirectX 12 Agility SDK — Microsoft DirectX 12 Agility SDK License
Copyright (c) Microsoft Corporation.  
*Compliance note:* `AgilitySDK/D3D12Core.dll` is redistributable; `d3d12SDKLayers.dll` is a development debug layer and is excluded from shipping (`NOX_DIST`) and packaged game builds.

### FFmpeg (optional via `NoxUI::VideoFFmpeg`) — LGPL v2.1 or later
Copyright (c) 2000-2026 the FFmpeg developers (https://ffmpeg.org).  
*Compliance note:* Built without `--enable-gpl` and without `--enable-nonfree` (pure LGPL v2.1+). When enabled, link dynamically as shared DLLs and distribute `LGPL-2.1.txt` (from `NoxCore/vendors/NoxUI/LICENSES/LGPL-2.1.txt`) and this notice alongside the application.

### Zstandard (`zstd`) — Dual-Licensed BSD-3-Clause / GPLv2
Copyright (c) Meta Platforms, Inc. and affiliates. All rights reserved.  
*License election:* Noxiouse uses and redistributes `zstd` strictly under the **BSD-3-Clause License**.

---

## Nox Engine Modules (MIT License)

Copyright (c) 2026 VanKalanchoe. Each module includes its own `LICENSE` and `THIRD_PARTY_NOTICES.md`:
- **NoxRHI** (`NoxCore/vendors/NoxRHI`) — Slang, D3D12MA, VMA-Hpp, NRI/NRD, Streamline
- **NoxUI** (`NoxCore/vendors/NoxUI`) — FreeType, msdf-atlas-gen, ThorVG, GLM, yaml-cpp, SDL3, optional FFmpeg/dav1d
- **NoxAudio** (`NoxCore/vendors/NoxAudio`) — miniaudio, stb_vorbis, Steam Audio, GLM, yaml-cpp
- **NoxNet** (`NoxCore/vendors/NoxNet`) — GameNetworkingSockets, OpenSSL, Protobuf, Abseil, GLM
- **NoxMCP** (`NoxCore/vendors/NoxMCP`) — cpp-httplib, nlohmann/json
- **NoxTasks** (`NoxCore/vendors/NoxTasks`) — Taskflow

---

## Third-Party Libraries & Copyrights

### MIT License
- **Jolt Physics** — Copyright 2021 Jorrit Rouwe (https://github.com/jrouwe/JoltPhysics)
- **Box2D** — Copyright (c) 2022 Erin Catto (https://box2d.org)
- **EnTT** — Copyright (c) 2017-2026 Michele Caini (https://github.com/skypjack/entt)
- **Coral** — Copyright (c) 2023 Studio Cherno (https://github.com/StudioCherno/Coral)
- **FastNoise2** — Copyright (c) 2020 Jordan Peck (https://github.com/Auburn/FastNoise2)
- **FastSIMD** — Copyright (c) 2022 Jordan Peck (https://github.com/Auburn/FastSIMD)
- **meshoptimizer** — Copyright (c) 2016-2026 Arseny Kapoulkine (https://github.com/zeux/meshoptimizer)
- **tinygltf** — Copyright (c) 2017 Syoyo Fujita, Aurélien Chatelain and contributors (https://github.com/syoyo/tinygltf)
- **tinyobjloader** — Copyright (c) 2012-2019 Syoyo Fujita and contributors (https://github.com/tinyobjloader/tinyobjloader)
- **xatlas** — Copyright (c) 2018-2020 Jonathan Young (https://github.com/jpcy/xatlas)
- **OffsetAllocator** — Copyright (c) 2023 Sebastian Aaltonen (https://github.com/sebbbi/OffsetAllocator)
- **filewatch** — Copyright (c) 2017 Thomas Monkman (https://github.com/ThomasMonkman/filewatch)
- **ankerl::unordered_dense** — Copyright (c) 2022 Martin Leitner-Ankerl (https://github.com/martinus/unordered_dense)
- **Taskflow** — Copyright (c) 2018-2026 Dr. Tsung-Wei Huang (https://github.com/taskflow/taskflow)
- **spdlog** — Copyright (c) 2016-present Gabi Melman and spdlog contributors (https://github.com/gabime/spdlog)
- **{fmt}** — Copyright (c) 2012-present Victor Zverovich and {fmt} contributors (https://github.com/fmtlib/fmt)
- **GLM** — Copyright (c) 2005-2026 G-Truc Creation (MIT / Happy Bunny License)
- **yaml-cpp** — Copyright (c) 2008-2015 Jesse Beder (https://github.com/jbeder/yaml-cpp)
- **msdf-atlas-gen & msdfgen** — Copyright (c) 2020-2026 Viktor Chlumsky (https://github.com/Chlumsky/msdf-atlas-gen)
- **ThorVG** — Copyright (c) 2020-2026 ThorVG Project (https://github.com/thorvg/thorvg)
- **D3D12 Memory Allocator (D3D12MA)** — Copyright (c) 2019-2026 Advanced Micro Devices, Inc.
- **VulkanMemoryAllocator (VMA) / VMA-Hpp** — Copyright (c) 2017-2026 AMD / VMA-Hpp contributors (MIT / CC0 1.0)
- **cpp-httplib** — Copyright (c) 2017 yhirose
- **nlohmann/json** — Copyright (c) 2013-2026 Niels Lohmann
- **Brotli** — Copyright (c) 2009-2016 The Brotli Authors
- **stb (`stb_image`, `stb_vorbis`, etc.)** — Copyright (c) 2017 Sean Barrett (MIT / Public Domain)
- **bcdec** — Copyright (c) Sergii Kudlai (MIT / Public Domain)
- **bc7enc_rdo (`bc7enc.cpp`, `rgbcx.cpp`)** — Public Domain / MIT (Binomial LLC / Richard Geldreich)
- **miniaudio** — Public Domain (Unlicense) / MIT-0 (David Reid)
- **Expat** (via Skia) — Copyright (c) 1998-2000 Thai Open Source Software Center Ltd and Clark Cooper, (c) 2001-2025 Expat maintainers
- **HarfBuzz** ("Old MIT" License) — Copyright © 2010-2022 Google, Inc. and the HarfBuzz contributors
- **NoxML** — Copyright (c) 2026 VanKalanchoe

### BSD-3-Clause / BSD-2-Clause Licenses
- **Tracy Profiler** (optional, disabled in `NOX_DIST`) — BSD-3-Clause — Copyright (c) 2017-2026 Bartosz Taudul
- **Zstandard (`zstd`)** — BSD-3-Clause — Copyright (c) Meta Platforms, Inc. and affiliates
- **Skia** — BSD-3-Clause — Copyright (c) 2011 Google Inc.
- **libwebp** — BSD-3-Clause — Copyright (c) 2010 Google Inc.
- **libjpeg-turbo** — IJG License and BSD-3-Clause — Copyright (C) 2009-2026 D. R. Commander. This software is based in part on the work of the Independent JPEG Group.
- **GameNetworkingSockets** — BSD-3-Clause — Copyright (c) 2018 Valve Corporation
- **Protocol Buffers (Protobuf)** — BSD-3-Clause — Copyright 2008 Google Inc.
- **OpenEXR / Imath** (via OpenVDB) — BSD-3-Clause — Copyright Contributors to the OpenEXR Project
- **Blosc** (via OpenVDB) — BSD-3-Clause — Copyright The Blosc Development Team
- **Snappy** (via OpenVDB) — BSD-3-Clause — Copyright 2011 Google Inc.
- **libvorbis, libogg** (only NoxEditor: Package Game's sounds) — BSD-3-Clause — Copyright (c) 2002-2020 Xiph.org Foundation
- **xxHash** — BSD-2-Clause — Copyright (c) 2012-2021 Yann Collet
- **LZ4** (via OpenVDB) — BSD-2-Clause — Copyright (c) 2011-2020 Yann Collet
- **dav1d** (via optional FFmpeg) — BSD-2-Clause — Copyright © 2018-2026 VideoLAN and dav1d authors

### Apache License 2.0
- **Slang Shader Compiler** — Apache-2.0 WITH LLVM-exception — The Khronos Group Inc. / NVIDIA Corporation
- **KTX-Software** — Apache-2.0 — The Khronos Group Inc.
- **OpenVDB** (optional editor cooker) — Apache-2.0 — Academy Software Foundation
- **oneTBB** (via OpenVDB) — Apache-2.0 — Intel Corporation
- **OpenSSL** (via NoxNet) — Apache-2.0 — The OpenSSL Project Authors
- **Abseil C++** (via NoxNet) — Apache-2.0 — The Abseil Authors

### zlib / PNG / bzip2 Licenses
- **SDL3** — zlib License — Copyright (C) 1997-2026 Sam Lantinga
- **Recast & Detour** — zlib License — Copyright (c) 2009 Mikko Mononen
- **zlib** — zlib License — Copyright (C) 1995-2026 Jean-loup Gailly and Mark Adler
- **libpng** — PNG Reference Library License v2 — The PNG Reference Library Authors
- **bzip2** — bzip2 License — Copyright (C) 1996-2019 Julian R Seward

### Bundled Fonts (SIL Open Font License 1.1)
- **Inter** — Copyright 2016 The Inter Project Authors (`NoxEditor/assets/fonts/inter/OFL.txt`)
- **Open Sans** — Copyright 2020 The Open Sans Project Authors (`NoxEditor/assets/fonts/opensans/OFL.txt`)

### Icons (ISC License)
- **Lucide** — Copyright (c) 2022 Lucide Contributors, portions (c) 2013-2022 Cole Bemis (Feather, MIT) (`assets/Icons/lucide-LICENSE.txt` in a game)

### Other Licenses
- **Clipper2** — Boost Software License 1.0 — Copyright Angus Johnson 2010-2025 (https://www.boost.org/LICENSE_1_0.txt)
- **.NET runtime** (in games with **.NET Runtime** on) — Microsoft .NET Library License — Copyright (c) Microsoft Corporation (`dotnet/LICENSE.txt` and `dotnet/ThirdPartyNotices.txt` in a game)
- **Visual C++ runtime** — Microsoft Visual Studio redistributable code — Copyright (c) Microsoft Corporation

---

## Standard License Texts

### MIT License
Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

### BSD-3-Clause License
Redistribution and use in source and binary forms, with or without modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following disclaimer in the documentation and/or other materials provided with the distribution.
3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote products derived from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

### BSD-2-Clause License
Redistribution and use in source and binary forms, with or without modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following disclaimer in the documentation and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

### Apache License 2.0
Licensed under the Apache License, Version 2.0 (the "License"); you may not use these files except in compliance with the License. You may obtain a copy of the License at http://www.apache.org/licenses/LICENSE-2.0. Unless required by applicable law or agreed to in writing, software distributed under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.

### zlib License
This software is provided 'as-is', without any express or implied warranty. In no event will the authors be held liable for any damages arising from the use of this software. Permission is granted to anyone to use this software for any purpose, including commercial applications, and to alter it and redistribute it freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not claim that you wrote the original software.
2. Altered source versions must be plainly marked as such, and must not be misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
