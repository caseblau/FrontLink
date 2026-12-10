# What comes next

The state on 10 Dec 2026: the network core, battle sync, lobby, overlay, Steam transport, launcher, Withdraw and
operations are ported and tested (9177 checks, and the installer's own tests). Nothing has run in the real game yet. The installer is one small file
(`FrontLinkSetup.exe`, about 60 KB) that downloads the rest from this repository's latest release.

## 1. Run on the current game build (blocks everything)

The Steam beta build `public_beta-27168147` (base_shell stamp `0x6b1422b1`, base_main `0x6b14229c`, 5 Dec 2026) is not
in `offsets/gtmf.ini`, so FrontLink stays out of the game and the installer refuses it.

- Done (10 Dec 2026): the patterns for all 78 code sites are in gtmf.ini, made from the default branch's files
  (public_beta-26834468). 59 match the site's own code; 19 (vtables, globals, constants, and two look-alike
  functions) match the code that points at the site. `make_patterns --check` finds all 78 at the database's own
  addresses, also with the fallback layout an unknown build gets.
- Checked on the beta, public_beta-27274441 (10 Dec 2026; base_shell `6b19c8eb`, base_main `6b19c8d2`): 63 of 78
  sites found, so FrontLink stays out there, as it should. Of the 15 (`make_patterns --check` says why):
  - 5 match with field offsets left out, so only fields moved: large offsets grew by 0x318 (link_manager,
    0x3B80 -> 0x3E98) or 0x478 (seat_board 0x3110 -> 0x3588, state_base_load_carried 0x30D0 -> 0x3548), one by 0x10
    (shellphys_explode), and formation_issue's stack frame changed. The objects these code paths use are bigger:
    a new layout, checked in the game.
  - 10 changed their code (divisions_flare, fireman_start, human_on_hit, human_vtable, menu_box_result, seat_unseat,
    shellphys_launch, techn_on_hit, trench_crater, trench_dig): these need finding by hand in a disassembler.
  So this beta needs a database update like any other; the patterns carry over everything else (63 sites). The
  default branch (supported) is the one to test in the game until the beta becomes the default.
  (The installer still refuses builds that release.json doesn't list: an unknown build is for testing until checked.)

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

Done one way: when MiusPlayer is installed, the installer's Install asks, then removes it by its own install record
(`mp_installed.json`: its files go, the game files it kept in `mp_backup` come back) once the release is known to suit
the game, and installs FrontLink (`--switch` on the command line). A damaged record or one pointing outside the game
folder is refused. Back the other way: uninstall FrontLink, then install MiusPlayer with its launcher (FrontLink's
installer cannot drive MiusPlayer's). Tested on fake game folders only (`installer\tests`).

## 5. Smaller things

- Done: the input subclassing finds the game's window again when the game makes a new one (checked once a second; an
  old window someone else subclassed over FrontLink is left as it is).
- Done: on an unsupported build the menu program adds "FrontLink is off: this game build is not supported yet" to the
  game window's title (the overlay needs the build's layout, so it can't draw), with a newer FrontLink if one is out.
  Visible in windowed mode and Alt+Tab; the title is put back when the game unloads FrontLink.
- Signing: apply to SignPath Foundation (needs the public repository and one release), then set the secret
  `SIGNPATH_API_TOKEN` and the variable `SIGNPATH_ORGANIZATION_ID`; release.yml signs from then on (not tried yet).

## Ideas from other mods (researched 9 Dec 2026)

What other multiplayer and co-op mods for single-player games do, against FrontLink. Most important first.

1. **Find the game's code by byte patterns, not addresses.** UE4SS, Reloaded-II and FFXIVClientStructs search for
   each hook site by a byte pattern with wildcards, so most game patches don't break them. FrontLink already has the
   scanner (`gamedb.cpp`: `pattern`, `pattern_offset`), but none of the 78 code sites in gtmf.ini has a pattern, so
   every game patch still breaks it, like MiusPlayer.
   - Write `tools/make_patterns`: from a supported build's binaries, for each site, the shortest pattern around it
     that matches exactly once, with the address bytes wildcarded. Add the patterns to gtmf.ini.
   - Let an unknown build run when every code site matches exactly once and the newest layout's checks pass;
     otherwise FrontLink stays out, as now. Struct field offsets can't be found by patterns, so they still come from
     the newest layout and need sanity checks.
   - Quick way to a supported build today: in Steam, game Properties → Betas → None gives the default branch, which
     was public_beta-26834468 (supported) when MiusPlayer 2.8.7 came out. That build's binaries are also what
     make_patterns needs.
2. **Sign FrontLinkSetup.exe.** Unsigned downloaders get SmartScreen and antivirus warnings (Reloaded-II had over 300
   false-positive reports in one release). SignPath Foundation signs open-source projects for free from GitHub
   Actions. It needs an OSI-approved license, a public repository with automated builds and one earlier release.
   FrontLink has no LICENSE file yet: add 0BSD, the license of the MiusPlayer code it builds on. FrontLink already
   avoids the worst trigger: the game loads it, nothing injects a DLL.
3. **Crash dumps.** Mods with many players collect minidumps (Source mods with Sentry, or Crashpad). FrontLink only
   has a guard handler for its own hooks. Write a small dump (stacks only: Sentry found full-memory dumps too large)
   to `users\frontlink_logs` when the game crashes in or under FrontLink code. Upload nothing; the player sends it.
4. **Drift reports.** Factorio and OpenTTD say a checksum mismatch shows *that* games drifted, not *why*; Factorio
   saves both sides' state for that reason. FrontLink sends position hashes (`MSG_DESYNC_PROBE`). On a mismatch, have
   both games log the units of the group that differs (position, health, crew), so a bug report carries the cause.
5. **Don't send enemies the other player can't see (versus).** Interest management: send only what the receiver
   needs. MiusPlayer already leaves out units the other player hasn't spotted; FrontLink sends every unit. Left out
   until spotted, they cost no bandwidth and a modified game can't show hidden enemies. The sight system already
   knows who is spotted.
6. **Tell players about updates in the game.** Reloaded-II and Velopack-based apps check for updates themselves.
   Check GitHub's latest release at most once a day from the main menu, and show "FrontLink x.y is out - run
   FrontLinkSetup". When two players' versions differ, name the version each has.

State of these (10 Dec 2026): all six are written and tested, except what needs the outside world:
1. `src/engine/patterns.cpp` (scanner, pattern maker, references), `tools/make_patterns.cpp` (make, `--check`),
   `GameDb::try_patterns`; all 78 sites have patterns.
2. `LICENSE` (0BSD) and the SignPath step in `.github/workflows/release.yml`; needs the SignPath sign-up.
3. `src/engine/crash_dump.cpp`: `out\frontlink_crash_<program>_<date>_<pid>.dmp` (about 40 KB), the last 5 kept;
   `[log] crash_dumps = 0` turns it off.
4. `src/sim/systems/drift_system.cpp`: every 10 s the host sends hashes of standing units' places per group of 32;
   a joining game that differs asks for the group and logs each unit more than 1 m off (`drift:` lines). Places
   only; health and crew could go the same way.
5. `TransformSystem::shown_to`: in versus an enemy the other player hasn't spotted (nor for 20 s after) is not sent;
   his game keeps it where it was last seen. Drift probes leave those out too.
6. `src/engine/update_check.cpp`: the menu program asks GitHub's latest release at most once a day
   (`users\frontlink_update.txt`; `[update] check = 0`: never) and the menu's status line says when one is newer.
   A host that turns a player away for the version now sends its network version, and the error says who should update.

Already in line with what others do:
- Steam traffic uses ISteamNetworkingMessages over Valve's relays, the API Valve recommends. MiusPlayer used the
  deprecated ISteamNetworking.
- Late joiners get a full snapshot first, as in R.E.P.O.'s L.A.T.E. mod.
- Units are sent by priority within each connection's budget, a form of interest management.

Sources: [Reloaded-II signature scanning](https://reloaded-project.github.io/Reloaded-II/CheatSheet/SignatureScanning),
[UE4SS: fixing missing AOBs](https://docs.ue4ss.com/dev/guides/fixing-compatibility-problems-advanced.html),
[FFXIVClientStructs signatures](https://www.mintlify.com/aers/FFXIVClientStructs/dev/signatures),
[SignPath for open source](https://about.signpath.io/product/open-source),
[Microsoft: code signing options](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/code-signing-options),
[Reloaded-II releases (Defender false positives)](https://github.com/Reloaded-Project/Reloaded-II/releases),
[Sentry: minidumps](https://docs.sentry.io/platforms/native/guides/minidumps/),
[Sentry: dumps too large on SteamOS](https://blog.sentry.io/not-so-mini-dumps-how-we-found-missing-crashes-on-steamos),
[Factorio: desynchronization](https://wiki.factorio.com/Desynchronization),
[OpenTTD: desync](https://andythenorth.github.io/OpenTTD/docs/desync.html),
[Steamworks: networking](https://partner.steamgames.com/doc/features/multiplayer/networking),
[L.A.T.E. late-join mod](https://thunderstore.io/c/repo/p/Nilaier/L_A_T_E/).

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
