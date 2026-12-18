# What comes next

The state on 10 Dec 2026: the network core, battle sync, lobby, overlay, Steam transport, launcher, Withdraw and
operations are ported and tested (9554 checks, and the installer's own tests). Nothing has run in the real game yet. The installer is one small file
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

- The tags are put back once the turn has been carried out. That is when the save has a new turn (`frames`), or its turn
  phase has changed (`op_stream.turn_phase`). It is checked every 2 s from 6 s after the turn starts, for at most
  90 s. MiusPlayer only waited 6 s, and a slow turn (many battles to work out) lost its tags. Tested with a turn that
  takes three saves; the real game's timing still needs a test.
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
- Signing: ready on our side. That means release.yml signs new releases only and checks the signature, the artifact
  configuration is in `.signpath/`, and the README has the code signing policy and privacy sections. Still to do, by
  the owner: apply to SignPath Foundation, then set the secret and variable (SIGNING.md). Not tried yet.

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
3. `src/engine/crash_dump.cpp`: `out\frontlink_crash_<program>_<date>_<time>_<pid>.dmp` (some hundred KB), the last 5
   kept; `[log] crash_dumps = 0` turns it off. Since item 42 with the memory round the crash's registers, and the game's
   recording beside it.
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

## Practices review (researched 10 Dec 2026)

A second round: how co-op mods, RTS netcode and game-networking articles handle the hard parts
(`reports/Multiplayer mod practices review.md`, kept out of git). Its main point: FrontLink's synchronization model
is past what the well-known co-op mods ship. The risk is the step from "the harness passes" to "the real game
behaves", so the work is making each failure explain itself. Done in this round (all headless, all tested):

1. **Lost state is sent again at once.** A connection judges a packet lost a round trip after it went, once a later
   one is acknowledged (QUIC's time threshold). Before, it waited for 33 newer packets, which is over a second at
   FrontLink's rates. Systems can send an unreliable message *tracked* (`Session::send_msg_tracked`) and hear whether
   it arrived (`ISystem::on_delivery`). Transforms and poses use it: what a lost packet carried is due again at once.
   Measured over a line losing packets in bursts: 1.2 s after 200 units stop, 76 were still more than 5 cm off
   without this and 0 with it. Mean transform error in the main session test fell from 0.022 m to 0.005 m.
2. **Rate control judges loss over 16 or more packets, smoothed.** Before, 3 lost out of 10 on a 5% line was enough
   to cut the rate, so pose traffic dropped by 30%.
3. **Bursts of loss** (Gilbert-Elliott: `burst_enter`, `burst_leave`, `burst_loss` in `LinkConditions`) and scripted
   condition changes in the tests.
4. **Unit state that a joining game's own simulation changed is put back.** When the host checks a unit and finds it
   unchanged, it sends "still version N" (`MSG_STATE_SAME`, unreliable). A game holding N compares the unit with what it
   saved right after loading N, and loads N again if they differ. Before, such drift stayed until the host's unit
   changed.
5. **Every message decoder is fuzzed** (41 types, plus state differences and the packet reader). Inputs a decoder
   accepts must encode back to the same bytes. `build.bat asan` runs all the tests under AddressSanitizer; so does
   GitHub Actions. Found and fixed: a junk packet far ahead in sequence made every later real one look too old (only
   the connected peer could send one, since datagrams pass the endpoint's checksum first).
6. **Playout delay rises fast and falls slowly** (0.15 s and 8 s time constants, by time, not per frame). The share of
   moving units drawn past their newest snapshot is now counted (`extrapolated_share`). It is high, about 90%, and
   that is by design: a unit is sent only when the joining game's guess would be 3 cm off.
7. **Crash signature**: one line, `<hash> <code> <module+offset> < <caller> ...`, the same on every machine for the same
   crash. It goes in the log and in `out\frontlink_last_crash.txt`, and the next start reports it.
8. **Collect logs** in the installer (see the README).
9. **Field witnesses** in `make_patterns --check`. For a site found only with field offsets left out, it prints which
   offsets moved (old → new) and sums them up per field. On beta 27274441: +0x3b80 → +0x3e98 (link_manager),
   +0x3110 → +0x3588 (seat_board), +0x30d0 → +0x3548 (state_base_load_carried).

Second part of this round:

10. **The battle waits for a dropped player.** A player lost from a battle (his slot kept for `resume_grace`) pauses it
    for everyone until he is back, for at most `[session] wait_for_lost` seconds (60; 0 turns it off). Otherwise his
    units fight on without him. Every game's status line says so ("Waiting for p2 to come back (45 s)"). Leaving on
    purpose frees the slot at once and doesn't pause. The clock message carries it, so the network version is now 2.
11. **Soak test**: 10 minutes of battle in about a second. 24 joins, 8 of them returning players, 15 leaving, 5 dropping
    without a word, the line changing every 15 s (latency, jitter, loss, bursts). At the end every game present has
    every unit in place, the reliable backlog is 0, memory is flat (12.6 → 12.9 MB), and only the dropped were waited
    for. It found a test-harness gap (a leaving game's goodbye was never delivered), now fixed.
12. **Network detail**: hovering the player panel shows, per connection, round trip (and its lowest), jitter, loss,
    up/down KB/s and "upload full" when this game sends all the rate control allows. A joining game also sees how far
    behind the host units are drawn and how many are drawn from their last speed.
13. **Loss judged with the ack delay allowed for** (`max_ack_delay`, 40 ms): the other side acknowledges with its next
    packet, up to a tick later. False losses fell from 388 to 88 resends in the stopped-units test, which still ends
    with 0 units off.
14. **Safe mode**: the same crash twice in a row with FrontLink's code on the stack makes the next start leave
    FrontLink out once (the window title says why), so a FrontLink bug can't stop someone from playing; the start after
    tries again. `[log] crash_guard = 0` turns it off.
15. **The menu looks like the game's.** MULTIPLAYER on the main menu is typed in the game's own typewriter letters
    (read once, read only, from the game's language pack: `ui/game_font.*`), underlined under the mouse with a tip, as
    the game's entries are. It opens one page in the style of the game's GAME SETTINGS and CONTROLS: a table with two
    sections, HOST GAME (game type, sides, password, port, START HOSTING) and JOIN GAME (address, password, CONNECT,
    Steam friends who host); clicking a section's bar opens it. The panel ends after its last row and the way back is the
    game's small exit icon in the screen's bottom left corner (or Esc), as on the game's pages. The lobby is the same
    table (PLAYERS, GAME, its buttons in a last row). The letters are drawn 1.25x their size in the texture, as the game
    draws them. A value is
    changed by clicking it, as in the game. `build\ui_preview.exe <game> <out>` draws the screens to PNG files.
16. **Joining made easier** (from what other multiplayer mods offer). A host answers a small info question (InfoRequest
    / Info, `net/probe.*`): name, FrontLink version, network version, game build, players, game type, sides, password,
    closed, in a battle. JOIN GAME lists the games on this network (asked by broadcast on ports 1943-1946) and the last 8
    hosts joined by address (`users\frontlink_recent_hosts.txt`), every 2 s while the page is open, with their ping; a
    game whose FrontLink or build does not fit says why (UPDATE, OTHER BUILD, FULL, CLOSED) before anyone tries. Old hosts
    don't answer and are still joinable. The answer is no bigger than the question (256 bytes) and at most 64 a second,
    so it can't amplify an attack. A refusal says what to do in plain words (`reject_advice`). In the lobby: every
    player's FrontLink version (MSG_HELLO / MSG_VERSIONS; old games show "an older FrontLink"); the host can kick, ban
    (by player id and address, for this session), close the game to new players (a dropped player still comes back),
    copy the address and open Steam's invite dialog; the lobby has its chat. All old packets and messages are unchanged,
    so 0.3 games still play with these.
    Not done yet: friends-only / public games (needs Steam lobbies), hosting from a saved game, a turn timer, a port
    check for the host.
17. **Problem reports with every side of the same minutes** (from how Factorio, OpenTTD, Overwatch and in-game bug
    reporters handle "it was unstable"). A recorder in every game keeps the last 10 minutes of log lines in memory,
    detail included, with a sample of the line every second. F8 or REPORT and a short note: the host's game gathers every
    player's recording (asked SEND / ALWAYS / NO; the reporter's own without asking), each on the host's clock by its
    measured offset, cleaned on its own PC (`clean_log`), into one zip in `out\frontlink_reports\`. With
    `[report] upload_url` the host uploads it in the background (`ReportUpload`, WinHTTP, https only).
    `tools/report_view.html` shows it: the games side by side, ping / loss / units drawn behind / frame rate / upload /
    units off over time, the moment of the report marked. FrontLinkSetup's Collect logs adds the newest report.
    To do: deploy `tools/report_server/` (needs the developer's free Cloudflare account) and set `upload_url` in the
    released `frontlink.ini`.
18. **The lobby as the place the battle is set up from.** CHOOSE THE BATTLE opens the game's Skirmish / Missions /
    Operations screen for the lobby's game type (MiusPlayer's open_stock_screen: the Skirmish entry and the screen
    switch, now `optional` code sites); a banner over it leads back (LOBBY, F9). Every player's lobby says what the host
    is setting up; the game type follows the screen the host is on; the lobby comes back when the host leaves the screen,
    and in every game after a battle. Untested in the real game: opening the screens from the overlay, the Skirmish
    screen's hour / size / sides read live (`opmenu.skirmish_setup`, `skirmish_spec`).
    Next: choices made in the lobby itself (season, sides, battle size, point limit), written into the game's Skirmish
    screen - each needs its field found and tried in the game first; the Missions and Operations lists read for the
    players (mission and operation names).
19. **Fixed in 0.5.1: the game build was never recognised in the real game.** A build matched only when every module
    listed for it was loaded, and no program loads all fourteen (the menu program has no battle modules). Every game
    ran as an unknown build by its patterns, with the fallback layout (2026n, the beta's) on the 2026 default branch:
    wrong offsets for whether a unit is drawn, soldiers' animation, heading and seat, the player's squads - and with no
    RVAs, the animation manager, end of battle, ground, map objects, fires, trenches, statistics and Withdraw were off.
    The first two-player test's reports (units vanishing and reappearing, odd movement, desync) all came from this.
    Now base_shell / base_main decide, and the other listed modules count where loaded (`match_build`, tested).
20. **Fixed in 0.5.1: a player's deployment was not seen by the host** (the first test's reports). Two causes. The
    engine says "deployment" (gamemode 0) before FrontLink is up in the battle program, so the first phase seen was
    the initial orders: through all of deployment nothing counted as the battle - no unit list, no places sent. Now the
    last gamemode is kept and the battle opens in deployment when none came. And placing units on the deployment
    screen is no order (MiusPlayer: "in a skirmish nothing of it came through here"): in co-op a unit of the player's
    side his own screen moves more than 1 m from the host's place is his placement - his game keeps and sends it, the
    host takes it from a player who commands that unit, passes it on, and keeps it there a while after deployment.
    Also: a paused battle's clock stands still, and every place sent then has the same time - all but the first were
    dropped; the newer one now replaces it. Tested (`test_coop_deployment`); needs the real game.
21. **Fixed in 0.5.1: chat** ("the chats are not visible, when host types the player doesn't see and the player can't
    write anything"). Neither game had a single chat line in its log: outside the lobby, chat worked only in a battle -
    on the Skirmish screen or the operation's map Enter did nothing and nobody's lines were shown. Now Enter opens the
    chat line in the menus too (the game does not get that Enter), lines show over the game, and the players panel
    says "Enter: chat". Keys were read as ASCII only, so a player on a Cyrillic (any non-Latin) keyboard layout could
    not type: now the key's character on his own layout (`ToUnicodeEx`), the clipboard as Unicode, the overlay draws
    UTF-8, Backspace takes a whole letter, a long line is cut between letters. Addresses, ports and passwords stay ASCII.
22. **0.5.2: a player picks his side in a skirmish** (reported: "no options for player to skirmish, it needs to pick its
    side"). The host's Skirmish screen used to decide alone: together both played the host's side, versus the player
    the other one. Now the player's lobby has YOUR SIDE (as set up / Germans / Soviets; `[player] side` sets it from
    the start). It goes to the host (`MSG_LOBBY_SIDE`, older hosts ignore it) and shows by his name in every lobby.
    When the host's battle starts and it does not give him that side, the host's game turns its own battle round
    (`BattleFile::mirror`, as MiusPlayer's SWAP SIDES) before its battle program reads it and sends the players that
    one: versus, the player gets his side and the host the other; together, everyone plays it. The first player (by
    slot) who asked decides. Nothing is written into the game's memory or the profile. Tested (`test_lobby_sides`);
    turning the host's own battle round needs the real game. The player's own squads: item 36.
23. **Next: the host sets the skirmish from the lobby** (the lobby's step 4). The host's lobby has YOUR SIDE, BATTLE
    SIZE (1 to 4) and HOUR, each "As on the screen" to start with. CHOOSE THE BATTLE writes them into the profile's
    Skirmish setup (`ccombat.cfgpack`, `i_opgame:opgame`: `user_side` / `enemy_side` as a pair, `bat_size`, `hour`).
    The game's Skirmish screen reads that file as it opens. Only numbers already there are changed, nothing else in the
    file. Year, season, weather and battle type are positions in the screen's lists, so they stay on the screen.
    `[skirmish] side / size / hour` keep the choice. Tested on a built setup file; the screen reading it needs the
    real game.
24. **Next: the layout checked on live units** (`game/layout_check.*`). Five seconds into a battle, up to 64 units are
    read through the layout's offsets. A unit's rotation must be a rotation, and its stored inverse the transpose. Its
    place, speeds and (a soldier's) condition must be plausible. If more than a fifth of the units fail one test, the
    layout does not fit. On an unknown build FrontLink then writes no unit places or condition in that battle, and the
    players panel says so. On a known build the result is only logged, which calibrates the check. Tested: the right
    offsets pass, and offsets moved by 1 to 8 floats (or a mirror image) fail.
25. **Next: signing is ready on our side** (SIGNING.md). Only new releases are signed, so an ordinary push asks
    SignPath nothing. The run waits for the approval, and the signature is checked before publishing. The installer's
    name and version are tied in `.signpath/artifact-configuration.xml`. The README has the code signing policy and
    privacy sections, and FrontLinkSetup shows the privacy note.
26. **Fixed next: an empty setting with a note after it** (`upload_url =   ; the developer's report server`) was read
    as the note. So every report was also sent to a "server" named after that note. The zip was saved too, but the
    message said "Sending the report to the developer". Now the value is empty. A value that starts with `;` or `#` right after `=`, with no space between, is still a value.
27. **Written, not tested yet: an operation's battle that starts before the command tags are back** (the test of
    2026-12-11, 0.5.3). The turn is carried out with both sides player-led, and the battle began from the same map
    program that had ended the turn, before the tags went back. So the host could command and see the other player's
    units, and the player's game refused the battle ("cannot be started": nothing to turn round) and stayed on the map.
    Now: the host's battle description is put right before his battle program reads it and the players get it
    (`BattleFile::opponent_not_user`); `BattleFile::mirror` turns such a file round all the same; the stage goes
    through the battle (`FL_OP_STAGE`), and the map program after it puts the tags back once its map is up, only in the
    operation they belong to (`sidecar_op` note). The ceasefire offered at once was probably the same cause.
    From the same test: the uncompressed save, the layout check's false alarm and the chat's name colours are item 30. When
    the only other player's game cannot start the battle, the host is back in the lobby with the reason (item 28).
28. **Tested without the game only: the host decides, once every game is there** (`sim/systems/ready_system.*`). When the
    host starts a battle, or ends deployment or the initial orders, it happens for everyone. Only a game that is not there
    yet holds it back. Up to 0.5.3 READY was only shown, and each game's Start button was its own. (A first version, never
    released, asked every player for READY and Start, as MiusPlayer does for its two; the user wants the host's word.)
    - *In a battle* the host's Start steps the phase once every game is in it (not loading, not lost), the others follow. A
      player's Start tells the host that he has finished. A player whose connection is lost is waited for as long as his
      place is kept; KICK ends it.
    - *Skirmish:* the host's start is held on the screen while a game is not in the lobby, and carried out when it is.
    - *Operation:* the map takes no clicks while the turn's battles wait for such a game. The turn itself still needs "next
      turn" from both: the other player's moves are collected then.
    - *Mission:* the start is only seen when the game starts its battle program, so the game stands still for up to 30 s
      (`launch_wait`), then the host is back in the lobby with the reason. The same when no player's game can prepare the
      battle. So the Missions screen takes no clicks until every game is there (item 30). To find: the screen's own start.
    - *Pause and speed* are the host's too (item 29); a player's keys ask him.
    - To check in the real game: the three Start hooks on 26834468 (MiusPlayer's addresses), the held skirmish start, the
      way back to the lobby (above all from an operation), and that the map's clicks come back.
29. **Written, not tested yet: what was off without anyone noticing.**
    - *Seven features never ran on the 2026 builds*, though their code and addresses were there: the shared end of a
      battle, captured ground, the map's objects, fires, trenches and craters, battle statistics, animations (and gun
      angles). `[layout.2026]` listed only the fields that had moved since 2024 and inherited nothing, so 64 were missing
      and each feature switched itself off ("not known in this build", in every battle log up to 0.5.3). Now written out,
      each checked against MiusPlayer; a test compares the layouts, and the log says *why* something is unknown.
      **They run in the real game for the first time with this**, so the next battle test should look at each of them.
    - The managers are looked for until they are there, not for ten seconds, and one whose battle is still being built
      (no cells, sides or objects yet) is asked again instead of given up.
    - *The battle clock* (`engine/engine_clock.*`): pause, speed and battle time shared on 2026 too - up to 0.5.3 each game
      ran on its own time and the pause for a lost player did nothing. To check: the pause key with two players, the ESC
      menu (it must not pause), a player's pause key (it only asks), x2, a slow PC, and that the timer is the game's own again after the end.
    - *KICK in a battle*, from the players panel. A kicked game took it for a lost connection and was back within seconds,
      from the lobby too: it is now turned away for 30 s, which ends its retries (`RejectReason::Kicked`).
30. **Written, not tested yet: the rest of the 2026-12-11 test.**
    - *The chat that did not work.* A game joined in Steam opened the overlay a frame before its view had the session: the
      player sat on HOST GAME, which has no chat, and Enter hosted a game of his own (his log: five lines said to nobody).
      In a session those pages now give way to the lobby.
    - *A player who left was waited for.* Over Steam the goodbye was thrown away by closing right after it: the host saw a
      lost connection 8 s later and kept the place. The close now waits 120 ms.
    - *Versus: only one's own units can be selected* (`interf_set_selection`, MiusPlayer's filter). Before, the other
      player's units showed their state, plan and ammunition. Units of an unknown side stay selectable.
    - *Files travel packed* (`core/pack.*`: Windows' MSZIP) to games that said they take it: operation saves, ground files,
      recordings. To measure: how small a 20 MB save gets, and the hitch while it is packed.
    - *Missions:* no clicks on the Missions screen until every player's game is in the lobby, instead of a game that stands still for 30 s.
    - *The layout check* no longer judges by the stored inverse: on an unknown build it would have stopped FrontLink from
      moving units for nothing. Names in the chat have their player's colour.

31. **Tested without the game only: everything MiusPlayer did better.** FrontLink compared with it part by part; only the
    host's control of start, phases, pause and speed stays different on purpose.
    - *Movement:* units shown by the host's battle time instead of this PC's, steering, wheels and tracks, standing
      vehicles left to their springs, seated soldiers never moved (a crash).
    - *Clock:* whole 5 ms steps, a speed worked up to and held when a PC cannot follow.
    - *Start of a battle:* no states or seats in the first 12 s, trucks by place alone (a crash), trenches and craters made
      while the battle is built are seen, memory checks no longer a quarter of the frame in big battles.
    - *Ceasefire:* the button's text was wrong (it said AGREED after one word); it names who is missing, works in a paused
      battle and counts a player whose connection dropped. A line says who proposes it and who withdraws.
    - *Leaving:* when the host leaves a battle the other players go back to the menus after 4 s; the battle runs on while
      another window is in front.
    - *Operations:* the copy was sent again and again in some phases; the end of its
      battle no longer tries to open the host's operation in the other player's game; moves that never come no longer lock the host's "next turn".
    - Smaller: a slow line's animation, a wound undone by an older condition, vehicles that began the battle different,
      orders refused for numbers the interface leaves unused, short key presses, sides in missions.
    - From another reading: a game that joined while its battle was still being built never matched the host's numbers
      and would have got no unit states; the send rate stayed at its lowest after a bad patch; a soldier hit in the
      first seconds could be hurt twice; a map still on its way over a slow line was queued again every 30 s; a player
      who had only half of a battle when the host's program changed ignored the next one; a late joiner's statistics of
      the battle so far held up the shots and orders of now, and one message lost from a full queue stopped them for
      good; a list of more than about 13,000 objects was never sent, and that player's game would have taken no unit
      states at all.
    - Not taken: the joining side's scouting finds on the operation's map, 13 save slots.
    - To check in the real game: all of the above, first the start of a battle, then movement, then the ceasefire.

32. **Tested without the game only: the battle says whether it is in step.** Every 10 s the player panel's detail says for each player
    how many standing units were checked and are in place, and the status line says so when some are not (F8 then sends
    every game's log). A vehicle moved a long way at once takes its wheels along. To check in the real game: join during
    a battle and watch the vehicles in the first seconds.

33. **First two-player report (2026-12-16, an operation): the other player could not click on the map.** His game had loaded
    a copy to look at, restarted for it and came back; the host then sent him the same copy again, unpacked (17 MB), and the
    map to give orders on waited 80 s behind it. Fixed as described under Operations in ARCHITECTURE.md; the restart itself
    is announced now, so the line should not be gone for 15 s each time. Tested without the game only. The log now says why
    a copy is only to look at (the turn's phase, whether its battles are on): to read in the next report.

34. **Written 2026-12-16, not tried in the game yet: the other reports of the first two-player operation.**
    - "The crew of the guns just move for no reason, all the time, then stop after advancing": the AI commander was never
      switched off in versus (MiusPlayer does), so the host's computer ordered the other player's troops about. And after 60 s
      away from their gun the game cancelled their orders and walked them back, for every squad its own player does not lead.
      Both stopped (ARCHITECTURE, "The AI commander and the gun crews"). Seats are also put back once in the first 8 s of the
      initial orders, as places are.
    - "Undo changes" gave the player's side to the computer: the map's undo file was an older one.
    - A ceasefire was a total defeat for the host: each side's losses came from its own player's game. Now the host's count.
      The battle group lost with it is the operation's own rule, not the defeat: the enemy held the square it attacked and no
      square next to it was free (ARCHITECTURE, "End of battle").
    - 98% of shots and 73% of hits refused by the joining game: ammunition is found by what it is when its number is another's
      here, and descriptions are matched by their contents in pieces. The log says why each was refused.
    - To check in the next game's logs: `commander: the computer commander is off`, no `orders: 10 s: the game itself gave`
      line on the host, `numbers: by their contents ... recognised` in the thousands, few refused shots and hits, both sides'
      force at the end.
35. **Written 2026-12-16, not tried in the game yet: gun crews running off, and the lobby (from the first 0.5.6 battle).**
    - That battle's log had the above in order: 126 shots and 4,526 hits, none refused, no order from the computer.
    - Gun crews still ran off. A rule was written that kept a shelled crew at its gun. **Removed after 0.5.7** (item 38): it
      changed a rule of the stock game, and it was not the cause.
    - Hosting again after leaving the lobby went back to co-op. Now the sides stay as they were in the lobby.
    - A player's side request turned the battle round although the host had picked his side in the lobby. The host's counts now.
    - BATTLE SIZE says how many squads a size allows (6, 10, 14, 18: the game's own table).
    - If a crew runs off, `seats: ... changed places` and the squads of `orders:` say who and when.
36. **Written 2026-12-16, not tried in the game yet: the joining player picks his own squads in a skirmish** (reported: his
    battle group was random). The game draws the other side's squads itself as the battle starts ("AI list" in
    `out\ccombat.log`); FrontLink left that alone.
    - His lobby has YOUR SQUADS, CHOOSE: his own Skirmish screen opens, set to his side and the host's date and size. Start
      there sends the squads to the host (`MSG_FORCE`); no battle starts and no program restarts.
    - The host's game puts them in the place of the drawn ones before it builds the battle (ARCHITECTURE, "The joining
      player's squads"). They are offered again after each battle.
    - Only versus, only public_beta-26834468. Both players need this version. The game has no price limit for a player, so
      there is none here; both lobbies show the points.
    - To check in the next logs: the host's `force: ...'s own squads are in the battle: N of N`. `out\ccombat.log`'s "AI list" is
      written after that, so it lists his squads too.
37. **Compiled and tested, not tried in the game yet (2026-12-16): a report says what every unit did.** The reports of gun
    crews leaving their guns could not be answered from the logs, which had only totals. Now each game records every unit, squad
    and order, and the moment a crew member's mode changes (ARCHITECTURE, "What every unit did").
    - What the player sees (2026-12-16): the men run away from the gun, the gun stays, and it still counts as crewed. So they keep
      their seats: getting out, and the 60 s crew watch, are not it.
    - Found on the way: a joining game is never told where men at guns stand (ARCHITECTURE, same part). Whether that is what he
      sees is open. Compare one man's `pos` in both logs: the same in both means the game's own decision, different means this.
38. **Written 2026-12-16, not compiled, not tried in the game: the computer's deployment is kept off another player's units, and
    the squad picker's faults.**
    - The player's word: a crew cannot leave its gun, the game has its own rules for a broken gun, and the fault is only there
      with the mod. So the question was what the mod's battle does to those units that a stock game does not. Found in the
      0.5.6 logs and the game's code: the host's computer commander still deployed the joining player's units when deployment
      ended, and put squads of his under "AI control" and "AI maneuver" (ARCHITECTURE, "The AI commander and the gun crews").
      With AI maneuver on a gun's crew walks off for far crates, and squads and soldiers move by themselves. Stopped now.
    - **Not proven** that this is every case the players saw. To check in the next battle: the host's log line
      `commander: its deployment was kept off N parts`, and no `the game itself gave another player's units` line. In a report:
      `ai_maneuver` and `trips` of the guns that are named - both must stay 0 unless their player switched them on.
    - The rule that held crews near their guns (written the same day) is out again: it fought the result, not the cause.
    - The rule of item 35 (crews stay under heavy fire) went out in 0.5.7 by mistake and is removed after it (2026-12-17, the
      player: "the gun crews stuff is just breaking the game"). It changed a rule the stock game has too. `crews_hold` is gone
      from frontlink.ini; a line left in an installed one does nothing.
    - A player's picks were dropped when the host changed date or size afterwards, and his screen's list cleared. Kept now.
    - A skirmish is never turned round for a player's side (reported: the host picked Soviets, got Germans and random troops).
    - The lobby's side, size and hour counted only the first time the Skirmish screen was opened in a run.
    - A closed session left the picker half open.
39. **Every report the players sent, and where it stands (list made 2026-12-17; none of the fixes is confirmed in a game).**
    - 0.5.4, "the player cant click anything on the operational map": item 33, in 0.5.5. Not tried since.
    - 0.5.4, "when player klicks undo changes the AI takes over temporary": item 34, in 0.5.6. No operation turn played since.
    - 0.5.4, "the crew of the guns just move for no reason": item 34, in 0.5.6. Reported again on 0.5.6, so not enough.
    - 0.5.4, "when clicking ceasefire my unit that attacked got rauted and the battlegroup is gone": the result's count, item
      34, in 0.5.6. The lost battle group was put down to the operation's own rule from reading, and nothing was changed.
    - 0.5.6, "in the lobby the battle size is numbered from 1 to 4": item 35, in 0.5.7.
    - 0.5.6, "As host i picked soviets but it turned me to germans and randomized my troops...": items 36 and 38, in 0.5.7.
    - 0.5.6, "the gun crews on the player side just run abandoned the guns...": item 38, in 0.5.7. Not proven to be every case.
    - 0.5.6, "the problem with sync, the units are not there where host has them" (report 194953_2): item 40, written
      2026-12-17, not compiled, not released. The joining game's own check found one unit off: it passed over every man with
      a seat.
    - **Open, not understood:** 0.5.6, "the game has finished, " (report 195035_3). The text is cut off; the player has not been
      asked what happened.
    - Two reports had no text (A Ghost on 0.5.4, case blau on 0.5.6).
40. **Released in 0.5.8 (2026-12-17, tests pass), and not enough - see 41: a gun's crew stands where the host has it.** The report's logs
    name no single unit, so the cause was looked for in what the two games cannot agree on. Found: a man with a seat was never
    placed from the network and never compared. That is right for a man inside a vehicle and wrong for a gun's crew, whom the
    game steps like men on foot (ARCHITECTURE, "What every unit did"). Each game walked those men about on its own - which is
    also what "they run from the gun and it still counts as crewed" looks like in one game and not in the other.
    - In the battle their places are the host's now. Switch: `[session] crew_places`. Not in deployment or the initial orders
      (0.5.8; that was the gap, item 41).
    - **Not proven** that this is what the players saw. To check in the next battle: the log line `world: N soldiers have a
      seat at an open place`, `drift:` lines that name crew men, and both screens side by side on one gun's crew.
    - The joining game's log line `647 kept from leaving a vehicle they ride there`: read from the game's code 2026-12-17 (an
      earlier note here guessed, and was wrong). A seated man's update asks his vehicle every step whether he must get out
      (adv_physic 0x7bf73-0x7c022, the vehicle's routine 0x10d830; the values it looks at are the ones offsets/gtmf.ini calls
      "gets out in the danger"). The manual has the rule: riders get out on a direct threat (3.2.1, fast move). Each game judges
      the danger itself. The number counts the steps in which the joining game said "out" for a man the host's game still had
      seated, and the mod wiped it. It is about men who ride, on the joining PC only; it is not the gun crews.
    - **What the crew report itself says, against the manual (2026-12-17).** The host's note at 19:47: "the infantry squads got
      ordered to move but the gun run away for no reason". The logs of that battle: the joining player gave one order in the
      battle, a move for 54 units at 193 s, and the note was written 90 s later. The manual, 3.2.9 and Table 3.6: with AI
      maneuver on, a heavy weapon's crew "leaves the weapon to look for its commander when the link is lost"; with it off the
      crew does not leave its position. The host's log at 73 s has the host's game giving the joining player's units two orders
      from inside the commander's deployment, the routine that switches AI maneuver on (item 38). So: his infantry and their
      commanders walked off as ordered, the crews left behind lost the link, and with AI maneuver switched on by the host's game
      they went after their commander. The gun stays and the men keep their seats. That is the fault 0.5.7 stops. **Not proven**:
      that AI maneuver was on for those very crews - 0.5.6 did not record a unit's settings; 0.5.7 does (`ai_maneuver`).
    - Heavy weapons in the manual are guns, heavy machine guns and mortars alike (crews, crates, the same rules): the joining
      side's MG-34, grenade launchers and 2.8 cm s.PzB.41 are "guns" here as much as the host's two ZIS-3.
    - **The manual**: `docs\support\gtmf_manual (eng).pdf` in the game's folder (version 2026.11.11). Read it before saying what
      the game does: 3.2.1 orders, 3.2.2 what units do by themselves (Table 3.6, AI control), 3.2.3 leaving vehicles and heavy
      weapons, 3.2.9 crates.

41. **Released in 0.5.9 (2026-12-18, tests pass) and seen in two battles: the joining player's gun crews stand at their
    guns in the host's game from deployment on.** Report 205542_1 of 2026-12-18, the first with 0.5.8 in both games and every unit's
    places in it: "the player guns crews still run".
    - **Measured:** when the battle began the host's game had all 23 men of his three Pak 40 at the map's parking corner
      (16384, 16384), 22.2 km from the guns; his 255 men on foot and his vehicles were where he had put them. The crews set
      off for the guns at a run. In his own game 20 of the 23 left their guns 0.6 s later on the very same heading
      (-0.66, -0.75) at the same speed. In the joining game the host's 34 gun crew men were in the corner too until the
      battle began; there 0.5.8 put them at their guns at once, and they stayed (4 m from the gun at the report).
    - **Cause:** in deployment a place for a man with a seat was refused (0.5.8 took them in the battle alone). In the battle
      the host decides, so nothing ever told the host's game where the joining player's crews stand.
    - **Change:** `crew_places` counts in every phase. Men inside vehicles stay their seats' (their game puts them right
      itself when the battle begins: seen in the same report). `crew_places = 0` is as up to 0.5.7.
    - **Not proven:** that the game keeps a crew man where he is written during deployment (it does for men on foot, and for
      crews in the battle); that the 0.5.6 reports were this (no places in them). Not looked up: which message carried the
      run into the joining game.
    - To check in the next battle, host's log: no `gun crews: ... is 22... m away from the gun he serves` after the start.
    - **Checked 2026-12-18 in two battles with 0.5.9 (reports 212030_1 and 212434_1):** both games had every gun's crew 4-5 m
      from its gun through deployment and when the battle began; no such line. Some 15-20 s into the second battle the crews
      of all 11 guns, the host's own eight too, stood 9-22 m from their guns. Not compared with a battle without the mod.
42. **Released in 0.5.10 (2026-12-18, tests pass), not tried in the game: a crashed game's data reaches the host.** The joining
    player's game crashed twice in the second 0.5.9 battle (report 212434_1 has the host's side alone: a crashed game
    cannot answer).
    - **Measured, from his two dumps:** both are access violations in the game's own spotting code (adv_game.codelib).
      The first, in the main thread 191 s into the program: `+0x115752` reads a unit pointer from a list of 0x68-byte
      records (unit 1119 of 1608) and finds `0x3f7fec96`. The second, in a worker thread 18 s into the next program:
      `+0x65d24` reads a pointer at +0x18 of a 0x30-byte contact record and finds `0x3f800000`. As two floats that is
      (0.9997, 0.0) and (1.0, 0.0): numbers where a pointer belongs. The second program had not simulated 12 s of battle,
      so no unit states or seats had been made in it. Both crashes came within seconds of a seat change in the same gun's
      crew at the host (188.3 s and 267.9 s, gun 12fe4c1).
    - **Not known: who wrote those numbers.** The dumps hold the threads' stacks and not the lists. A unit's turn begins
      "cos, 0.0" where the mod writes a unit's place (`EngineWorld::write_transform`), and the entries the mod puts into
      the game's spotting list end in two floats (1.0 for "seen"); either would do it only through a pointer or a list
      that is no longer the game's. Checked and ruled out: the list is grown with the game's own memory routines
      (`_aligned_malloc`, `_aligned_free`, adv_game 0xc8290).
    - **Change, so that the next crash says it:**
      - a dump also holds the memory the crash's registers point at (48 KB round each: the records being read);
      - the crashed game's recording of its last minutes is written beside the dump (`<dump's name>.log`, cleaned);
      - the next game that player joins hands both to the host, into `out\frontlink_reports\frontlink_crash_from_<player>_...`
        (the player is asked: SEND / ALWAYS / NO, `[report] share`; the two newest crashes of the last two weeks, once).
    - **Change, on a guess:** the mod read the game's unit list again only when its length changed. Now each use looks
      whether the list still has the unit's object where it had it, and reads the list again if not; the log says so
      (`world: the game's list of objects changed without its length changing`). Not known to happen: if that line never
      shows, this was not the cause.
    - An older host (up to 0.5.9) takes the files and drops them; the joining game counts them as handed over.

Still to do from the review:
- **A layout check on the menu's objects** too (the battle's units are checked, item 24). The vtable pointers in
  `.rdata` and sane counts.
- **CI pattern checks over archived game builds.** The game's binaries can't go in a public repository; this needs
  private storage or a self-hosted runner.
- A wire journal of the host's outgoing stream for replays, and a game-data hash in the handshake (which files matter
  needs the real game).

## From MiusPlayer's latest fixes (unreleased after 2.8.7)

- The joining player's off-map artillery and aircraft: FrontLink already sends the support call to the host.
- A gun or tank turning on the spot: turning counts as moving, when sending and in the rule that leaves a standing vehicle
  to the game's own suspension.
- Kept deployment: added. When versus deployment ends, the host puts each of the joining player's units back where his
  game had it for 8 s (`keep_deploy_seconds`), as it already did for seats.
- The host treating the joining player's squads as computer squads (crews acting on their own): confirmed in the real game and
  fixed here for the gun crews (item 34). The game asks it in some fifty more places; the ones seen so far are the commander's.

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
