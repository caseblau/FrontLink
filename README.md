# FrontLink

A multiplayer mod for Graviteam Tactics: Mius Front. It is a new base built on the game-side model of
[MiusPlayer](https://github.com/VampyrCat/MiusPlayer), with a new network core, a data-driven game database and
headless tests. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for what changed and why.

## Status

This is the base. It has:

* the transport, handshake and reliability layers
* sessions for N players, with reconnection
* clock sync and unit transform replication
* chat, the player roster and file transfer
* the engine plugin entry point, the build-specific address database and the hook framework
* byte patterns for the hook sites (an unknown game build can run when every site is found), crash dumps, drift
  reports, hidden enemies kept back in versus, and a notice in the menu when a newer FrontLink is out
* lost state resent at once, a pause while a dropped player can still come back, network detail in the player panel
  (hover it: also whether every player's units are where the host has them), crash signatures, safe mode after repeated crashes, and decoder fuzzing, ASan and a 10-minute soak test

MiusPlayer's game systems, the lobby and overlay, Steam and operations are ported (see the architecture doc). Nothing
has been run in the real game yet.

## Build

Needs the Visual Studio 2019+ C++ build tools.

```
build.bat          builds build\basic_network.codelib, build\frontlink_tests.exe, build\make_patterns.exe and
                   build\ui_preview.exe (the overlay's screens drawn to PNG files), then runs the tests
build.bat notest   build only
build.bat asan     the tests again with AddressSanitizer (build\asan\frontlink_tests.exe); GitHub Actions runs it too
```

## Install

Download `FrontLinkSetup.exe` from the repository's latest release and run it. That one file does everything:

* finds the game in your Steam libraries (or lets you choose its folder) and checks its build is supported. A game
  build newer than the release knows (Steam updated the game) is installed anyway, with a note: when the game starts,
  FrontLink checks every piece of the game's code it uses and runs only if they all still match - otherwise it stays
  out of the game (the window title says so) and single player is unchanged;
* downloads the latest release from this repository's GitHub Releases, checked against GitHub's SHA-256 and the
  release's own manifest;
* installs `bin\rel\x64\basic_network.codelib`, `frontlink\frontlink.ini` and `frontlink\offsets\gtmf.ini`, and makes
  the two program files (`root\programs\tacgame.progpack`, `opgame.progpack`) from your own game's `programs.flatdata`;
* keeps any game file it replaces in `frontlink_backup\` and records everything in `frontlink_installed.json`.

Run it again to update (a changed `frontlink.ini` is kept) or to uninstall (everything is removed and the backed-up
files are put back). It refuses while the game runs. If MiusPlayer is installed (it uses the same files), Install
offers to remove it first, as MiusPlayer's own launcher would; to go back, uninstall FrontLink and install MiusPlayer
again with its launcher.
Command line: `FrontLinkSetup.exe [--game <dir>] [--zip <FrontLink-X.Y.Z.zip>] (--install | --update | --uninstall | --status) [--switch]`
(`--switch`: remove MiusPlayer first). `installer\build_installer.bat` builds it and runs its tests.

**Reporting a problem in a game:** press **F8** (in a battle too) or **REPORT** in the lobby and say in a line what went
wrong. Every player's FrontLink log of the last minutes is gathered at the host into one report,
`out\frontlink_reports\frontlink_report_<time>.zip` on the host's PC, with the line's numbers every second (ping, loss,
frame rate, how far behind the host each player was). Each player is asked first (SEND / ALWAYS / NO, `[report] share`),
unless they reported it themselves; every log is cleaned on its own PC first (no passwords, public IP addresses or Steam
ids). A report also has what every soldier, gun, vehicle and squad did in those minutes, and who gave which order
(`[report] units = 0`: without). Made in the lobby within 30 minutes after a battle, it has that battle. With a report server (`[report] upload_url`, see `tools/report_server/`) the report goes straight to the developer;
otherwise attach the zip to an issue. `tools/report_view.html` shows a report: every game side by side on the host's clock.

**After a crash:** the game leaves a small dump and its FrontLink log of the last minutes in `out\`
(`frontlink_crash_...dmp` and `.log`). The next time that player joins a game he is asked whether they may go to the host
(SEND / ALWAYS / NO, `[report] share`); they arrive in the host's `out\frontlink_reports\` as
`frontlink_crash_from_<player>_...`. The log is cleaned first; the dump holds a small part of the game's memory at the
crash. Attach both to an issue.

**Reporting a problem with the install:** in FrontLinkSetup, **Collect logs** (or `FrontLinkSetup.exe --collect-logs`) puts a zip on
the desktop with FrontLink's newest logs, the newest crash dump and crash line, `frontlink.ini` and a summary of the
versions and game build. Passwords and public IP addresses are blanked out; nothing is sent anywhere. Attach the zip
to the bug report.

## Releases

`release.json` holds the version, the network version, the repository (`owner/name`) and the supported game builds
(they must match `offsets\gtmf.ini`). On every push to `main` GitHub Actions (`.github/workflows/release.yml`) builds
the module, runs the tests, builds the installer and, when `release.json` names a new version, publishes
`FrontLink-<version>.zip` and `FrontLinkSetup.exe` as a release. Locally: `build.bat`, `installer\build_installer.bat`,
then `tools\pack_release.ps1`.

### Code signing policy

`FrontLinkSetup.exe` is not signed yet, so Windows SmartScreen may warn before it runs. The project is to be signed
for free by [SignPath Foundation](https://signpath.org); [SIGNING.md](SIGNING.md) has the steps. Once SignPath has
accepted it, this section names them as the signer, and only release builds made by GitHub Actions from this
repository are signed, each one approved by hand.

* Committers, reviewers and approvers: the repository's owner, [caseblau](https://github.com/caseblau).

### Privacy

FrontLink sends nothing to anyone the player has not chosen, with one exception:

* **The update check.** At most once a day, the game's menu asks GitHub's public releases API whether a newer FrontLink
  is out. No information about the player is sent beyond what any web request carries. `[update] check = 0` in
  `frontlink\frontlink.ini` turns it off.
* **Games.** FrontLink connects only to the games the player hosts or joins (directly, or through Steam for a Steam
  friend's game).
* **Problem reports.** A report includes the other players' logs only when each of them agrees (`[report] share`). A
  report goes to a report server only when `[report] upload_url` is set; otherwise it stays in `out\frontlink_reports`.
* **The installer.** It downloads the release from this repository's GitHub Releases. **Collect logs** only writes a
  zip to the desktop.

## Use

Start the game from Steam. MULTIPLAYER on the main menu (in the game's own typewriter letters) opens a page like the
game's settings: HOST GAME (game type, sides, password, port) or JOIN GAME (an address, a Steam friend who hosts, or a
game from the list: games on your own network and hosts you joined before, with their game type, players, ping and
whether your FrontLink fits theirs). In the lobby every player's FrontLink version shows; the host can COPY the address
to give out, INVITE a Steam friend, close the game to new players, and click a player to KICK or BAN him; everyone can
chat (Enter: in the lobby, on the game's menus and in a battle, in any alphabet), and anyone can report a problem (F8). After hosting, the host picks the game type in the lobby and presses **CHOOSE THE BATTLE**: the game's own Skirmish,
Missions or Operations screen opens, with a LOBBY button over it (F9 too). The Missions screen takes no clicks until
every player's game is in the lobby. Every player's lobby shows what the host is
setting up (for a skirmish: the sides, battle size and hour), and in a skirmish or a mission a player picks his side there (YOUR
SIDE: Germans or Soviets; together everyone plays it, versus the host gets the other). In a skirmish that is a wish the host
sees: the sides are the ones he picks on his Skirmish screen, and are never changed for him. In a versus skirmish a player also picks his
own squads: CHOOSE under YOUR SQUADS opens his Skirmish screen, set to the host's battle; Start there sends them to the host
(otherwise the game picks them at random). When the host starts the battle there every player's
game starts it. **The host decides:** when he starts the battle, or ends deployment or the initial orders with the game's
Start button, it happens for everyone. It only waits while a player's game is not there yet - not back in the lobby, still
loading, not in that phase, or its connection lost - and then goes on by itself (the players panel says who is waited for).
READY, and a player's own Start button, tell the host that he has finished; they hold nothing up. The host can KICK a player who does not answer: in the lobby, or in a battle by clicking his name in the
players panel. In a battle the host's pause and
speed keys count for everyone; a player's ask the host (the panel says so), and it slows down for a PC that cannot keep up.
**Ceasefire:** everyone has the button under the ESC menu, host and players; the battle ends once every player has agreed,
and a line says who proposes it and who is still missing. If the host leaves a battle, the other players go back to the
menus and find him there. The lobby comes back by itself when the host leaves that screen, and for everyone after a battle. Settings are in
`<game>\frontlink\frontlink.ini`; logs go to `<game>\out\frontlink_*.log`.
What comes next, and what is still untested in the real game: [docs/PLAN.md](docs/PLAN.md).

