# Third-party code (PS4 port)

Code this fork copies or links, besides upstream source-recomp. Constitution principle IV:
every piece is listed with repository, pinned commit and licence. Nothing from Valve or Sony.

| Component | Source | Pinned | Licence | How it is used |
|---|---|---|---|---|
| DXVK (d3d9 only) | https://github.com/doitsujin/dxvk | TBD (T016) | zlib | Native D3D9 → Vulkan, statically linked |
| Mesa RADV + ACO | https://gitlab.freedesktop.org/mesa/mesa | 26.0.4 or 26.0.8 (T031) | MIT | Vulkan driver, statically linked |
| PS4 amdgpu winsys `port/mesa/ac_ps4_drm.c` | https://github.com/iHaiDeeZ/DolphinPS4 | TBD (T031) | MIT (file header) | Mesa on GNM |
| `patches/mesa-ps4.patch` | https://github.com/iHaiDeeZ/DolphinPS4 | TBD | Edits MIT Mesa files; to confirm with the author (T020) | Mesa on GNM |
| OpenAL Soft | https://github.com/kcat/openal-soft | TBD (T036) | LGPL-2.1+ | Audio |
| QR-Code-generator | https://github.com/nayuki/QR-Code-generator | TBD (T057) | MIT | QR on the help screen |
| OpenOrbis PS4 Toolchain | https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain | TBD (T005) | GPL-3.0 | Build toolchain (not linked) |

Read for reference only (not copied): shadPS4 (GPL-2.0+), DolphinPS4's `dolphin-ps4.patch`
(GPL-2.0+, swapchain over VideoOut: rewritten, not copied), PS4GL_GNM (MIT, pitfalls list),
ToGL (Valve). Leaked-code projects (nillerusr/source-engine "togles") are never used.

Orange Box SP for PS4 (sausage88) publishes no licence and no engine source: its controller and
options features are reimplemented from its public README description only, and the PC installer
follows the same steps (SteamCMD download, FTP upload to GoldHEN) with code written independently.
