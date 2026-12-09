# What comes next

The state on 9 Dec 2026: the network core, battle sync, lobby, overlay, Steam transport, launcher, Withdraw and
operations are ported and tested (9125 checks). Nothing has run in the real game yet. The installer is one small file
(`FrontLinkSetup.exe`, about 60 KB) that downloads the rest from this repository's latest release.

## 1. Run on the current game build (blocks everything)

The Steam beta build `public_beta-27168147` (base_shell stamp `0x6b1422b1`, base_main `0x6b14229c`, 5 Dec 2026) is not
in `offsets/gtmf.ini`, so FrontLink stays out of the game and the installer refuses it.

- Write `tools/find_sites`: for every site in gtmf.ini, search the new build's code for the old site's surrounding bytes
  (with the addresses masked out), and print the matches. One unique match per site gives a new `[build]` section.
- Check the new section with `--status` and with a short battle in the game; then add the build to `release.json`.
- Later: have FrontLink itself search for its sites when the build is unknown, so a game patch doesn't stop it.

## 2. Test in the real game

These are things the tests cannot show, in order:
1. A host and a guest on one PC (loopback), a quick battle: orders, shots, damage, the end of the battle.
2. Two PCs over the internet, then over Steam.
3. Whether the game draws (`render`) on the same thread that ticks. If not, the overlay's view needs a lock.
4. A late joiner, a guest that loses its line for 30 s, Withdraw.
5. An operation: two turns with moves from both players, then a battle in between.

## 3. Operations: open questions

- The tags are fixed 6 s after the turn starts. Read the game's turn phase instead of waiting.
- The other player's view of the turn's battles (View stage) has not been tried with a real save.

## 4. Living beside MiusPlayer

Today the installer refuses to install while MiusPlayer is installed (both replace `basic_network.codelib`). Give the
installer a "switch" mode: uninstall MiusPlayer through its own install record, then install FrontLink, and the other
way round.

## 5. Smaller things

- Make the input subclassing find the game's window again if the game makes a new one.
- A clear "this build is not supported yet" line in the menu, instead of FrontLink silently staying out.
- Sign `FrontLinkSetup.exe`, so Windows SmartScreen warns less on first run.

## From MiusPlayer's latest fixes (unreleased after 2.8.7)

- The joining player's off-map artillery and aircraft: FrontLink already sends the support call to the host.
- A gun or tank turning on the spot: FrontLink's receiving game applies every unit every step, so it has no
  "standing" shortcut to get wrong; turning counts as moving when sending.
- Kept deployment: added. When versus deployment ends, the host puts each of the joining player's units back where his
  game had it for 8 s (`keep_deploy_seconds`), as it already did for seats.
- Not taken: the host treating the joining player's squads as computer squads (crews acting on their own). MiusPlayer
  hasn't confirmed or fixed it either; it applies to FrontLink in the same way. To look at in the real game.

## Done in this round (from the code review)

- A guest goes back to the host after the host's program ends on purpose (its battle starts, its operation reloads).
- A rejected return to a battle no longer frees the session the battle's hooks still use.
- Offering the operation map again sends the same copy, so the merge doesn't take back the host's moves.
- A player can have at most 6 files and 200 MB on the way at once; the memory is taken as the data comes.
- A battle file that arrives before its launch message is kept for it (also the operation's map).
- Operations are paused while the host waits for players inside the game's start of a battle.
- On an unknown build FrontLink doesn't touch input at all; releases of keys and buttons always reach the game.
- A wrong join address shows its error at once, not after 4 minutes.
- Battle names from the host are checked strictly; ground files over 40 MB are not sent; the overlay never frees a
  texture the current frame still draws; the 2-minute wait for moves restarts while they are still coming.
- Restarts end the program with `TerminateProcess`, not `ExitProcess` (no teardown under the loader lock).
- The host's battle program retries its UDP port for 3 s; the operation's state number survives program restarts.
