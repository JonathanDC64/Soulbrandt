---
title: "Issue 952: Mac crash when HDR is switched off (Vulkan swap chain)"
author: maintainer
date: 2026-12-14
branch: master
touches:
  - port/ui/tests/ui_render_compare_stubs.cpp
  - cellAudio.d
  - cellAudio_old.d
  - des_route/route.txt
  - des_route/route_steps.txt
  - des_route/summary.json
  - docs/115-steam-for-online.md
  - docs/118-macos-spike.md
  - docs/119-portable-graphics.md
  - docs/121-enemy-perception.md
---

## Decided
- rsxcore (rsxc_hdr.inc swap resize) turns HDR off by resizing to RGBA8 first and setting the sRGB colour space after. The Vulkan swap chain still holds the scRGB/HDR10 colour space during that resize.
- MoltenVK windows have no RGBA8 surface format, so an RGBA8 swap chain uses the BGRA8 blit ("shadow", step L1). shadow_ok now ignores the leftover colour space: an RGBA8 chain is always sRGB (ps3recomp #436).
- A chain_make failure after chain_drop must not keep the old VkSwapchainKHR: retire it, and acquire only when nimages > 0 (otherwise make it again; no image meanwhile, as with a minimized window).

## Tried and ruled out
- Reproducing the BGRA8 path on Windows/NVIDIA: the window lists RGBA8 + sRGB, so it never runs there. Only a Mac shows it; test_gpu_vk checks only the HDR on/off order.

## Watch out
- next_sem (the acquire semaphore stack) is uint32: acquiring on a dropped chain pops NULL semaphores until it wraps, then reads far out of bounds. The crash shows up in gpu_vk_swap_acquire, frames after the real failure.
- In a crash report's des.log, "[VK] the window takes no swap chain of format N" uses gpu_format numbers (28 = RGBA8, DXGI numbering), not VkFormat.
