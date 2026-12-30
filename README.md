# Elden Ring Boss Counter

This is the source code. The ready-to-use program is on [Nexus Mods](https://www.nexusmods.com/eldenring/mods/12143).

Small overlay that shows the current boss, time spent on it and deaths, plus total play time and deaths when you are not fighting. Everything is picked up from the game, there is nothing to start or stop by hand.

It is a separate program. It only reads the game's memory, it doesn't inject anything and doesn't touch game files or saves.

Made for game version **1.17.2** (exe 2.7.2.0), started **without Easy Anti-Cheat**. If EAC is running the counter stays detached.

## Using it

1. Set the game to Borderless Windowed.
2. Start `EldenRingBossCounter.exe` and pick **Play offline**. It finds the game through Steam, or asks for `eldenring.exe` if it can't, and starts it without EAC.

Pick **Counter only** if you use a mod launcher (me3, Seamless Co-op and so on) or start the game yourself. The counter waits for the game next to the clock, right click its icon for the menu.

To play online close the counter and start the game from Steam as usual.

| Key | |
| --- | --- |
| F7 | list of all fights |
| F8 | full / small / hidden |
| PgUp, PgDn | select a boss in the list |
| Home, End | deaths -1 / +1 |
| Insert | felled / unbeaten |

You can leave a boss and return whenever you want, time and deaths carry on from where you left. Rematches are counted separately.

Results are in `%APPDATA%\EldenRingBossCounter`, with a backup from every start. For OBS add `obs\overlay.html` from that folder as a browser source (local file).

## Building

MinGW-w64 with C++20 and CMake:

    cmake -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
    cmake --build build

There are MSVC settings in the CMake file too, but that build is untested.

`tests` covers the fight logic and runs on Linux as well:

    g++ -std=c++20 -Isrc tests/tracker_test.cpp -o tracker_test && ./tracker_test

## Using it in your own mod

The parts are independent, take what you need:

- `src/tracker.hpp` decides what counts as a fight, a phase, a death or a win. Plain C++, no Windows headers. Feed it a `Snapshot` about 10 times a second with `step()` and draw what `card()` returns.
- `src/game_reader.hpp` fills the `Snapshot`. It reads through the `Memory` interface, so inside the game process you only need your own `read()` (a guarded memcpy).
- `src/storage.hpp` saves and loads results.
- `src/launcher.hpp` and `src/steam_library.hpp` find the game and start it.
- `src/ui.hpp` is the GDI+ drawing. In a mod you will probably replace it with ImGui or whatever you already use.

After a game update check the offsets in `game_reader.hpp`: `0x5BF0` (boss bars in CSFeMan), `0x1E508` and `0x1DED8` (WorldChrMan), `0x730` (CSMenuMan).

Bosses are recognised by their health bar and names come from the game's own text, so modded bosses should work as long as they have a bar.

## Known problems

- Exclusive fullscreen hides the overlay.
- If the counter or the game crashes in the middle of a fight, that attempt may be counted wrong. Fix it in the F7 list.

## License

Mozilla Public License 2.0, see `LICENSE`.

You can use these files in your own mod, open or closed source. Keep the copyright notice, and if you change any of these files, publish the changed versions under the same license. Your own files stay yours.

## Credits

Offsets and code patterns come from [SoulSplitter](https://github.com/FrankvdStam/SoulSplitter), [fromsoftware-rs](https://github.com/vswarte/fromsoftware-rs) and [The Grand Archives](https://github.com/The-Grand-Archives/Elden-Ring-CT-TGA) table.

Font: EB Garamond, SIL Open Font License (`res/EBGaramond-OFL.txt`).

Not affiliated with FromSoftware or Bandai Namco.
