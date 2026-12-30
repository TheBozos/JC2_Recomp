# Release checklist

1. Confirm `VERSION`, `CHANGELOG.md` (its section dated), `recomplauncher.json`'s `built_<version>.ini` and the intended
   `v` tag agree. `cmake/bozo_engine.json` pins a published BozoEngine release (version and SHA-256).
2. Run `python -I tests/test_release_tools.py`. Keep logs outside tracked source.
3. Build from the disc as a player's launcher does: `python -I -X utf8 tools/jc2_build.py --disc <iso> --out <work>`
   (a heavy run: `--jobs` within the machine's limits). Run the staged game (`<work>/JadeCocoon2/jc2.exe`) from another
   folder: the boot, the title, Continue from a memory card.
4. `tools/make_release.py --version VERSION --kit KIT --out OUT --with-sources` exports the committed source and builds
   the static launcher with the pinned offline kit (or let the tag's workflow do it). Verify the player ZIP with
   `--verify-zip` and both SHA-256 files; inspect the licences and corresponding sources. No executable from the game,
   overlay, sound module, disc archive, save or generated game source may be shipped.
5. Extract to a separate writable player installation. Run the bundled compiler check and the launcher's `--self-check`
   with an invalid disc. Check the English and French screens and error handling. Cancel and resume a build with the
   owner's disc.
6. Prepare from an unmodified SLUS-20309 disc with the bundled tools. Test Play, the opening movie and its sound, the
   title, a New Game to the Jade Throne Room, a forest and a battle, a save at the hub and Continue, the settings
   (Options > Video, F2). Move the installation and recheck Play and preparation. Preserve the original saves; use
   isolated copies for automated runs.
7. Tag the version on main (`git tag vX.Y.Z`, push the tag). The tag's workflow builds Windows and Linux and makes a
   **draft** release.
   The Linux job also makes the AppImage (BozoEngine's `tools/appimage`, at the commit `tools/appimage.json` names) and
   `<the AppImage>-sources.tar`, the sources its GPL programs (GCC, binutils) ask for: attach both.
   Run the AppImage on a system without a compiler: it unpacks, builds from the disc and plays; `--play` starts the game;
   a newer one updates the folder. A real Steam Deck, in Desktop and Gaming Mode, when one is at hand.
8. Check the draft's player ZIP, the Linux tarball, the AppImage, the checksums and the sources archives. Publish after the player checks
   pass. Download the published artifacts, verify the hashes and install outside the checkout.
   After the first published release with an AppImage: RecompLauncher's store pattern for Linux becomes
   `JC2_Recomp-*-x86_64.AppImage` (the owner changes it on the site); before that a Steam Deck gets the archive without a
   compiler.
9. Confirm the installed launcher's `--version`, `source/release.ini`, the game's `built_from.ini` and the release
   version agree. Record the checked routes and remaining limits; do not claim a full playthrough from smoke tests.
