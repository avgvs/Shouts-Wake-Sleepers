# Shouts Wake Sleepers

An SKSE plugin for Skyrim Special Edition. Shout near someone asleep and they wake up and get out of bed. One word wakes the room, three words wake the house. They walk over to see what it was, look around, and their normal AI sends them back to bed.

- No ESP, no scripts. While someone investigates, a temporary invisible marker exists where you shouted.
- Shout in the street, and people asleep in houses whose front door is within earshot come outside to look. Never from dungeons or jails, and never people hostile to you.
- They stay out of it while you are fighting (optional), and at most 6 come per shout (adjustable).
- Children and followers wake up but don't investigate.
- Dragons and other shouting NPCs wake people too (optional).
- Silent shouts such as Aura Whisper and Throw Voice wake nobody. They are detected by the casting sound level of their magic effects, so silent shouts from other mods work too. More can be listed in the INI, which has Voice of the Emperor and Command Animal by default.
- Walls don't muffle the shout: only distance counts.

Requires [SKSE](https://skse.silverlock.org/) and [Address Library](https://www.nexusmods.com/skyrimspecialedition/mods/32444).

Settings: `Data\SKSE\Plugins\ShoutsWakeSleepers.ini`. Log: `Documents\My Games\Skyrim Special Edition\SKSE\ShoutsWakeSleepers.log`.

## Building

Requirements:
- Visual Studio 2022 with the C++ tools and a Windows SDK
- CMake
- vcpkg

```
git clone --recurse-submodules https://github.com/avgvs/Shouts-Wake-Sleepers.git
cd Shouts-Wake-Sleepers
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static
cmake --build build --config Release
```

CMake applies `patches/commonlibsse-ng-skyrim-1.7.patch` to the CommonLibSSE-NG submodule on configure, which adds support for Skyrim 1.7.99+.

The plugin is `build\Release\ShoutsWakeSleepers.dll`. It installs to `Data\SKSE\Plugins\`, together with `ShoutsWakeSleepers.ini`.

## Credits

A.V.G.V.S (author), Claude (code), CommonLibSSE NG and spdlog (MIT). License: MIT.
