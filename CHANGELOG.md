# Changelog

All notable changes for players. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org/).

## [Unreleased]

### Fixed
- Battle panels sliding off the side of the picture no longer show in the black bars beside it (a 4:3 picture in full
  screen on a wide screen, or 16:9 on a wider one).

## [0.2.1] - 2027-01-02

### Added
- The game keeps a log and, when it crashes or stops on an error, writes a report and says so in a message: folders
  `logs` and `crashes` of the user folder (the launcher's "Open game logs", RecompLauncher's Logs). Until now it closed
  without a word and left nothing to send.

### Fixed
- Random crashes back to the launcher (issue 3). Any number on the screen (HP, damage, levels, money) could, by bad luck
  in the timing, leave the game's code in a state it could not go on from. The swirl before a battle had the same
  mistake.
- Widescreen: panels no longer jump sideways. The speaker's portrait moved in and out at every line of a dialogue, the
  battle's panels jumped to the middle as the battle began, and the field menu's top panels did as it opened. The
  portrait and its speech bubble, and the battle's two panels, now stay at the picture's sides, and a menu's panels
  glide to their places.
- Loading a save state while a movie plays no longer closes the game.
- Sound: a longer and steadier queue, so a loading pause no longer cuts it (BozoEngine 0.7.128).
- Continue showed every slot as "Unregistered" when the save folder had been copied, restored or moved to another PC.
  The saves themselves were intact, and such a folder now loads as it is.

## [0.2.0] - 2026-12-30

### Added
- **An AppImage for the Steam Deck** and other Linux systems, `JC2_Recomp-<version>-x86_64.AppImage`: the Linux version
  with the compiler and everything else the build needs inside, so nothing has to be installed. It unpacks beside
  itself once, then opens the launcher; with `--play` it starts the game, for Steam's Gaming Mode. After an AppImage of
  VP2S by SylphiaWindy. RecompLauncher can install the game from it too. It built the whole game
  from the disc on Arch Linux; that build has not been played yet, and it has not been tried on a real Steam Deck.

## [0.1.1] - 2026-12-07

### Fixed
- New Game: the scene right after the opening movie (Levant warping into the Lounge) was blindingly white with green
  and cyan blotches. It now fades in from dark with a soft blur, as on the PS2. The fix is in the engine's depth of field
  (the blur), so any other scene that uses it is fixed too.

## [0.1.0] - 2026-12-07

The first release: Jade Cocoon 2 (USA, SLUS-20309) as a native PC game, built on your PC from your own disc by
Jade Cocoon 2 Launcher. Nothing of the game is in the download.

### Added
- The whole story, from the intro to the ending credits: the hub, the Arena, the four Forests, the Forest of Darkness's
  dungeons, Lilith's Lair and Levant.
- Battles, the field menu, the shop, the Warehouse, memory card saves (save at the hub, Continue from the title).
- The movies, the voices and the game's own music driver.
- Widescreen (16:9): a wider view, the HUD at the picture's edges, the window 16:9 too.
- Higher internal resolution, anti-aliasing, texture smoothing, full screen or borderless (the game's Options >
  Video, or F2).
- Options > Cheats, and Quit Game.

### Known issues
- Some effects are still being ported; a few forest effects may differ from the PS2 (the rain's puddle rings are too
  bright).
