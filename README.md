# robrun-selfleak

Full source release for my Rob Run external.

## Why I am releasing this

I accidentally left the private repository for this project public for a short window. Within hours, people who had clearly been watching my GitHub page every hour claimed they had "cracked" it. The repo went public at 11:00 PM, and by 4:00 AM they were already posting screenshots claiming a bypass. They did not break anything. They downloaded exposed code, removed the access checks, and called it a crack.

Rob Run is built on an open SDK where almost anything is possible client-side. Practically every cheat on the market looks the same on paper. The only real separator is whether a build actually respects the game's server-side validation, because plenty of features that work locally will still get accounts flagged server-side over time.

On top of that, this project never used the same protection stack as my other work. The binary had minimal protection applied, with only a few targeted functions virtualized so frame times would not take a hit. Even with a light footprint, it stayed undetected for over a month with more than 150 concurrent users online.

I was also the first person to figure out silent aim for this game. Even when nobody else had it, I handed it out to people anyway, along with plenty of other features, simply because I never liked the game and never cared to gatekeep it. Since people still tried to spin an accidental repo leak into fake clout, and plenty of public sources for this game already circulate anyway, here is the full codebase.

## What is inside

The entire client logic is intact:

- **Combat (`features/combat/`)**: Aimbot (`aim`, `aim-mods`) with smoothing, FOV controls, target filters, bone groups, humanizer, and no-recoil; Silent Aim (`silent`); Triggerbot (`trigger`); Spinbot (`spinbot`).
- **Visuals (`features/visuals/`, `draw/`, `gpu/`)**: Direct3D 11 + DirectComposition transparent overlay, Player ESP (skeleton, snaplines, customizable side/order labels, visible checks), Chams, 2D Radar, Map Pins, Loot ESP with category/rarity filtering and label grouping, World Objects, House/Plot Analyzer, Watermark HUD, Character/Weapon Skins, Vehicle Skins, and Unlock logic.
- **Player & Social (`features/players/`, `features/social/`)**: Freecam, Omni-Sprint, nearby player tracking, and local Friends management (`friends.cfg`).
- **Engine & Config (`sdk/`, `game/`, `config/`, `menu/`)**: IL2CPP/Unity object traversal, `GameObjectManager` / `RuntimeSceneManager` chains, local `.cfg` storage, and a standalone Dear ImGui menu (`menu/menu.cpp`) wired directly to every setting in `br_config`.

## Memory Backend Note

The kernel driver is excluded from this release. Because Rob Run runs Easy Anti-Cheat (EAC), standard user-mode memory APIs will not read or write the game process.

All memory calls go through `mem/mem.hpp` and `mem/mem.cpp`. Implement your own kernel read/write, module resolution, and region query primitives in `mem/mem.cpp` (`rr_drv_open`, `rr_attach`, `rr_read`, `rr_write`, `rr_query_region`, `rr_peb`, `rr_image_base`) to run it live.

## Building

Build as a Windows x64 Desktop application with Visual Studio 2022/2026 (MSVC x64, C++20/latest, Multi-Byte character set, static `/MT` runtime) using the included source files and `vendor/imgui`.

Link against standard Windows and DirectX libraries (`d3d11.lib`, `dxgi.lib`, `d2d1.lib`, `dwrite.lib`, `dcomp.lib`, `d3dcompiler.lib`, `dbghelp.lib`, `winmm.lib`, `windowscodecs.lib`).
