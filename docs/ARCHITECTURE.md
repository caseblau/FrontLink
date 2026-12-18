# FrontLink architecture

FrontLink is a multiplayer mod for Graviteam Tactics: Mius Front. It is a successor design to
[MiusPlayer](https://github.com/VampyrCat/MiusPlayer). It keeps MiusPlayer's proven game-side model and rebuilds everything
around it.

## What is kept from MiusPlayer

These parts are right, and FrontLink keeps them:

* **How it gets into the game.** The engine loads a replacement `basic_network.codelib`. The engine creates its `i_network`
  object from progpacks the launcher writes. No game files are changed. (`src/engine/abi.h` and `plugin.cpp` reuse the ABI that
  MiusPlayer recovered, under its 0BSD licence.)
* **Host authority.** The host's game is the only simulation that counts. A joining game keeps running, but each outcome it
  would decide itself is dropped at the engine routine that makes it. The host's outcome is then replayed through that same
  routine. In versus deployment, each player places his own units. In co-op deployment the host decides every unit, but
  a unit of his side a player moves on his own deployment screen is his placement: it goes to the host and the others
  (`TransformSystem`; placing units is no order).
* **Joining by battle file.** The joining game downloads the host's battle description and builds the same scene from it, so
  unit ids match.
* **Snapshot interpolation, dead reckoning and the delay-based rate controller.** MiusPlayer measured all three and they
  work.

## What is new

| | MiusPlayer | FrontLink |
|---|---|---|
| Structure | `session.cpp` alone is 312 KB, and systems read and write engine memory directly | Layers: `net` → `sim` (systems) → `game` (IWorld) → `engine`. Systems never touch sockets or engine memory |
| Game updates | Every address is compiled in per build (`BV(a,b,c,d)`). On an unknown build the whole mod turns off, and every Steam patch needs a new release | `offsets/gtmf.ini` holds build stamps, layouts and code sites. A code site can be a byte pattern, so unchanged hooks survive an update with no edit. Porting means editing a text file |
| Hooks | ~33 hooks installed one by one, so a feature can end up half-installed | Transactional `Feature`s: every hook is checked first, then all go in or none do, with rollback. A per-hook health report goes to the log, and everything is restored on unload |
| Reliability | Five separate schemes (states, events, images, ...), each with its own acks, timers and rate | One `Connection`: acks ride on every packet (seq + ack + 32-bit field), channels share them, and one rate controller budgets every byte |
| Head-of-line blocking | Events, states and files compete | Separate reliable channels: a 40 MB file on `CH_BULK` never delays an order on `CH_EVENTS` |
| Events on the wire | All 22 kinds use one 220-byte `ShotRec` | Each message has its own bit-packed encoding (`serialize()` written once for both directions) |
| Unit transforms | Fixed 15 Hz, at most 28 units of 38 bytes (+5-byte id) per packet | Priority accumulation per receiver within the connection's byte budget. ~14 bytes for a unit at rest, ~25 moving. Index gaps are delta-coded |
| Security | None. Any datagram from the right address is accepted | Stateless challenge cookie (SipHash), CRC on every datagram, request padding against amplification, password proof without sending the password, session ids. Hostile input fails to decode instead of reaching the engine |
| Players | 2, later 5 with restrictions | N slots (default 8), round-robin fairness, reconnection by player id within a grace period |
| Handoff to the battle program | ~50 undocumented `MP_*` environment variables | One `frontlink.ini`. Any key can be overridden as `FL_<SECTION>_<KEY>`, and the battle program inherits the overrides |
| Testing | Only inside two running games | `frontlink_tests.exe` runs host + clients over a simulated bad network in seconds. It covers reliability at 20% loss, handshake attacks, clock sync, position error, file transfer and reconnection |

## Layers

```
engine/plugin.cpp        GetFactory3, the i_network object, pipeline callbacks -> Runtime
engine/gamedb.*          build detection, layout fields, code sites (rva / pattern), from offsets/gtmf.ini
engine/patterns.*        byte patterns: scanning, making (rel32 / RIP-relative wildcarded), and finding data by the code
                         that points at it; tools/make_patterns makes them and checks a build
engine/crash_dump.*      small minidumps in out\ when the game crashes with FrontLink in it, the game's recording beside each
engine/update_check.*    "a newer FrontLink is out": GitHub's latest release, at most once a day
hook/hooks.*             Feature transactions: detour, vtable slot, import; report; restore
game/world.h             IWorld - all a system may ask of the game
game/engine_world.*      IWorld on engine memory (the only code that knows unit layouts)
sim/session.*            one game's side of a session: endpoint, Authority, systems, net ticks
sim/authority.h          who decides what; gate() for hooks; Injecting guard for replays
sim/systems/*            clock, transforms, chat+roster, file transfer (more to port: see below)
net/endpoint.*           handshake, slots, reconnection, datagram framing
net/connection.*         packets, acks, channels, fragmentation, RTT, rate control
net/serialize.h, quant.h unified bit-packed serialization; transform quantization
net/transport.*          UDP, in-process loopback, SimTransport (latency/jitter/loss/bandwidth)
```

### A frame

1. `tick` (every frame) → `Session::update(now)`. Datagrams are read and messages are dispatched to systems. Then, at `net_hz`,
   each system's `net_tick` runs and the connections write their packets.
2. `ctrl_tick` (before each simulation step) → `Session::pre_step`. The clock adjusts the time scale, and transforms write
   interpolated remote units into the world.
3. Engine hooks consult `Authority::gate(subject)`: run and replicate, run locally, or drop.

### Channels

| Channel | Type | Carries |
|---|---|---|
| `CH_STATE` | unreliable | unit transforms, animation, gun angles |
| `CH_LATEST` | unreliable, sequenced | clock, player wishes, roster |
| `CH_EVENTS` | reliable, ordered | shots, hits, orders, chat, map events |
| `CH_BULK` | reliable, ordered | files (packed for a game that said `MSG_FILE_TAKES`, `core/pack.*`), manifests, full unit states, the statistics so far for a player who joins |

A packet is judged lost once a later one is acknowledged and a round trip (with its variation) has passed since it was
sent. Reliable messages it carried go again at once. An unreliable message sent with `Session::send_msg_tracked`
reports its fate to every system through `ISystem::on_delivery`. Transforms and poses use this to resend what a lost
packet carried without waiting for the next refresh.

The battle's timer asks `ClockSystem::drive` every frame, paused or not (`engine/engine_clock.*`: `i_ctrltimer`'s step
detoured, its set speed / set pause / is paused slots hooked; all or none). While other players are in the battle:
* The host's pause and speed keys are everyone's. Another player's are his *wish* (`MSG_PLAYER_WISH`), a question to the
  host; the host's game tells everyone who asks for what (`MSG_CLOCK_WISHES`). The pauses the game makes by
  itself (the ESC menu, an event's box) are told apart by where the call comes from and are nobody's.
* A client runs at 0.25x to 4x the agreed speed to meet the host's time, and takes it over when it is 20 s away or new.
* Each client says where it is (`MSG_PLAYER_TIME`); the host slows down from 0.4 s of lead and stops at 0.9 s.
* A client that lost the host stands still for at most `wait_for_lost`.
* What is due is given to the game's timer in whole steps of 5 ms; a frame with none calls it at no speed. A call a frame
  made the battle run the faster the faster the PC draws.
* A speed above normal is worked up to, and held while the host's game or a player's draws 30 frames a second or fewer.
* Once both sides want a ceasefire no pause holds the last seconds up.

`sim/play_clock.h` follows the host's battle time as its messages arrive. Remote units are shown a little behind it (one
interval and twice the jitter), each step by the battle time the step covers (`sim/interp.h`). Vehicles another game
drives also get their steering, and their wheels and tracks are turned here by the speed they have. A standing one is left
to this game's suspension within 25 cm. A soldier seated here is never written: his vehicle places him.

Asking Windows whether memory can be read is slow, so `engine::readable` keeps its answers for half a second per thread.

A player's battle goes back to the menus when the host has left it (4 s after), or when the host has been lost for
`wait_for_lost`; from there his game finds the host again by itself.

The host's clock pauses a battle while a player lost from it can still come back (`wait_for_lost`, at most 60 s). The
clock message says how many are awaited, so every game shows why it stands still.

## Porting MiusPlayer's game systems

Each MiusPlayer system becomes one `ISystem` plus one `Feature` whose sites go in `offsets/gtmf.ini`. The order below
follows gameplay value:

1. ~~**Orders**~~ — done, see below.
2. ~~**Shots / explosions / flares**~~ — done, see below.
3. ~~**Hits and soldier condition**~~, ~~**vehicle damage and tracks**~~ — done, see below.
4. ~~**Full unit state**~~ (`statesync.cpp`, `state.cpp`, `xlate.cpp`) — done, see below.
5. ~~**Seats, animation, guns, spotting, end of battle, ground control, map objects, fires, trenches, statistics**~~ —
   done, see below.
6. ~~**Lobby UI and overlay, Steam transport, the launcher**~~ — done, see below.
7. ~~**Operations**~~ (the shared operational map) — done, see below.

### Orders (ported)

| Piece | File | Does |
|---|---|---|
| Message | `sim/orders.h` | `Order`: serial, kind, unit keys (delta-coded), one payload per kind: issue record (unit pointers as keys), aim, support. `OrderResultMsg` answers each one |
| System | `sim/systems/order_system.*` | joining game: `submit` keeps only units it commands. Host: token bucket (20/s, burst 60) → `check_form` → `Authority::commands` per unit → executor under `Authority::Injecting` → result |
| Sides | `game/battle_file.*`, `Authority::assign_sides` | the battle description's squads give each unit a side; the host commands `user_side`, joiners the other side in versus, the host's side in co-op. An unknown side is the host's alone in versus |
| Engine | `engine/engine_orders.*` | joining game: `formation_issue` detour, `i_formation` slots 21-24, the divisions fire mission; only calls returning into `adv_interf` (the player) are sent. Host: the same calls, keys turned back into objects. Versus, both games: `interf_set_selection` leaves the other player's units out of every selection |
| Sites | `offsets/gtmf.ini` | `code.formation_*`, `code.interf_reverse_return`, layout fields `unit.vt_reverse`, `divisions.*`, `squad.*`; layout `2026n` for the bigger squad record |

What it improves on MiusPlayer: every order is checked on the host (whose units, a known kind, finite places on the map,
a rate limit) and answered, a refused order says why, the three hook families install separately (a moved aim slot keeps
the main orders working), and a 12-unit move takes about 100 bytes instead of two 220-byte records.

Not yet done: soldiers seated in a vehicle (`ORD_HUMAN_*`) are not added to the order's units; the fire-mission slot is
checked only to hold an `adv_game` function until its address is mapped; nothing has been run in the real game yet.

### Shots (ported)

| Piece | File | Does |
|---|---|---|
| Message | `sim/shots.h` | `ShotEvent`: launch (record with its pointers as description numbers and unit keys, zero words left out), explosion, flare. `ShotsMsg`: a network tick's events, times as gaps |
| System | `sim/systems/shot_system.*` | `verdict()` for the hooks (`Authority::host_outcome`): the host runs and records, a connected joining game drops its own - also what follows inside a replayed one, which the host sends too - and one that lost its host runs its own. Joining game: replays the host's events in order before the next step, inside `Authority::Injecting`, past the hooks |
| Numbers | `sim/numbers.*`, `sim/systems/number_system.*` | the host's description table (number + fingerprint) to each joining game, which matches it with its own: anchors (unique fingerprints), then places in a run. The table is followed by every description's contents in 24 hashed pieces (`MSG_DESC_WORDS`): on the builds of late 2026 nearly every fingerprint holds a value of that run alone (13 anchors for 5690), so `match_words` first finds which pieces mean the same in both games. Shots' description numbers go through it |
| Engine | `engine/engine_shots.*` | detours of the launch, the explosion, the crew's detonation (whose explosion it is) and the flare; `replay()` turns numbers and keys back into this game's pointers ; ammunition that does not match its check is looked for by the check (`EngineWorld::ammo_ptr`) and refused if this game has none like it, or if the shot's other numbers (weapon) are not known to be the same thing here (`NumberSystem::sure`) |
| Sites | `offsets/gtmf.ini` | `code.shellphys_launch/explode`, `code.vehicle_detonate`, `code.divisions_flare`; layout `objman.slot_desc_*`, `objman.desc_rows/count`, `ammo.code`, `flare.params` |

What changes from MiusPlayer: one game decides every shot (MiusPlayer split them by unit owner), so a modified joining
game cannot fire for itself; no resend queue of its own (the events channel is reliable); about 77 bytes a shot instead of
220; the description matching also uses where a run cannot go (a place an anchor already has) and splits at the likeliest
run end, not always after the anchor before - in the headless test 99.5% placed right overall, 96% of descriptions at the
start of a run (93.5% with MiusPlayer's rule). A wrongly placed one is refused by the ammunition check, not fired wrong.

Not yet done: nothing has been run in the real game yet.

### Hits (ported)

| Piece | File | Does |
|---|---|---|
| Message | `sim/hits.h` | `HitEvent`: the unit struck, the routine's arguments, the unit's random state, place / direction / normal in the unit's own frame, the part struck as its place in the unit's part list, descriptions with the ammunition check. `ConditionsMsg`: soldiers' conditions |
| System | `sim/systems/hit_system.*` | `verdict()` kept ready for hooks on any thread; `record()` under a lock. Host: hits each tick, conditions that changed four times a second, all of them to a player who joins. Joining game: carries out the host's hits before each step, then puts the host's condition into each soldier |
| Engine | `engine/engine_hits.*` | the "I was hit" slot of both unit classes' vtables; `apply()` puts back the random state, the frame, the part and the descriptions, and calls the routine past the hook under an exception guard |
| Sites | `offsets/gtmf.ini` | `code.techn_vtable/human_vtable`, `code.techn_on_hit/human_on_hit`; layout `unit.on_hit_slot`, `techn.hit_seed`, `human.hit_seed`, `human.life`, `unit.parts/parts_count` |

What changes from MiusPlayer: the host decides every hit (MiusPlayer: the struck unit's owner). The part struck travels as
its place in the unit's part list, checked by its node number, so it works in an operation battle without waiting for a
unit's full state (MiusPlayer translated the render handle only once one had come, and dropped the hit until then). The
ammunition is checked as a shot's. A hit carried out on a soldier suspends the host's older condition for him until the
newer one comes, so the wound is not undone for a step (MiusPlayer put the old value back in between). About 83 bytes a hit
instead of 220.

Not yet done: full unit states still differ between games; a hit's part that is not in the unit's own part list
(something it carries) is taken only when its node group is one of the unit's, as before; nothing has been run in the
real game yet.

### Vehicle damage and tracks (ported)

| Piece | File | Does |
|---|---|---|
| Message | `sim/damage.h` | `DamageUpdate`: one vehicle's module damage, second part list, hatches and tracks - whole, or only the values that changed (index gaps). `TrackBreaksMsg`: a track and the wheel it broke at. `damage_diff` / `damage_apply` |
| System | `sim/systems/damage_system.*` | Host: reads every vehicle four times a second; one that differs from how the battle began goes whole once, then its changes; breaks from the hook (any thread) go out first; a late joiner gets every vehicle sent so far. Joining game, before each step: the host's breaks made, tracks reconciled (repair progress taken but kept short of done, a repair the host finished done here, a break that never came made after 2 s), the rest put in when new and every half second |
| Engine | `engine/engine_damage.*` | `IVehicleDamage` on the engine: the module map walked in order (pointers cached a second), the second list, the hatches, the track records; the track break routine detoured and called past the detour, under an exception guard, with the link manager's contacts |
| Sites | `offsets/gtmf.ini` | `code.track_break`, `code.link_manager`; layout `techn.modules/tracks/second/buttoned/end/repair_time/track_flag1/2`, `track.*`, `wheel.links_on` |

What changes from MiusPlayer: changes travel alone on the reliable channel (under 50 bytes for a few modules; MiusPlayer
sent the whole vehicle at each change and again every 3 s, split over datagrams when large), and a vehicle that never took
damage is never sent. A break reaches the joining game before the state that shows it - MiusPlayer allowed 3 s for its
two channels to disagree. A vehicle whose model differs here is counted and left alone, as before. In the headless test
every vehicle in both joining games and in a late joiner ends as the host's, the host's track repair finishes in the
joining games by their own vehicle step at the same moment, and a joining game's own break is dropped.

Not yet done: the 2026 betas' new track code (thrown tracks, torn-off wheels: MiusPlayer did not map it either) is only
covered through the same break routine; nothing has been run in the real game yet.

### Full unit state (ported)

| Piece | File | Does |
|---|---|---|
| Message | `sim/state.h` | `UnitStateMsg`: a unit's saved state as an XOR difference (run-length coded) against the version last sent to that player, with its version and base; `StateResyncMsg`: "not held here, send it whole". `IUnitState`, `LoadOptions`, `INumberTranslator` |
| System | `sim/systems/state_system.*` | The game that decides a unit saves it (vehicle 0.7 s, soldier 0.4 s, 1.6 s standing still), blanks its motion and sends what changed - only while the player's bulk channel has few messages waiting and within a share of the connection's rate. A joining game sends its own units (versus deployment) only while every number it saves means the same in the host's game. The receiver loads the newest state before the next step, inside `Authority::Injecting` |
| Numbers | `sim/systems/number_system.*` | besides descriptions, the host's object places (the list a state names other objects by), matched by a hash of each object's name; `identical()` |
| Engine | `engine/engine_state.*` | the units' own "save" / "load" commands; a load keeps this game's motion, animation handles, model points, seat handles, fittings and crates, in the battle its wheels and track runs, in versus what its player sees; loaded only when the part list's render handles are this game's; the base load routine(s) keep each object's part handles; the renderer's node look-up and matrix guarded by a vectored handler; the object manager's two look-ups give this game's numbers during a load |
| Sites | `offsets/gtmf.ini` | `code.state_base_load*`, `code.render_node_lookup/matrix`, `code.objman_vtable/object_by_place/desc_ptr`; layout `state.*`, `objman.places*`, `human.drawn/anim`, `techn.drawn/points/seats/fit*/wheels`, `wheel.size`, `track.run/total` |

What changes from MiusPlayer: no acknowledgement per version, no resend timers, no six versions kept per unit - the
bulk channel is reliable and ordered, so a difference is taken against the version last sent, and a receiver that does
not hold its base (a forged or stale one, a player back after a drop) asks once for the whole state. One rate controller
for all traffic instead of a second one for states. Object places are matched once per table on the joining side (MiusPlayer
matched both tables in both games). A joining game's own states reach the host only while its numbers agree; otherwise (an
operation's battle can number things differently) the host has those units by place, seat and animation alone.

As in MiusPlayer: no state goes into a battle in its first 12 seconds (`settle_seconds`, seats too) or before the numbers
are matched, and supply trucks never get one (the game crashes in its renderer soon after): they go by place alone. In the headless test (5% loss) every unit in two joining games
and a late joiner ended as the host's, about 15% of the state's bytes on the wire, and a forged difference was answered
with one whole state.

Not yet done: MiusPlayer's experimental handle rewriting (units whose render handles differ go by position, hits and
damage alone, as there by default); nothing has been run in the real game yet. (Units a player has not spotted get a
state every `unseen_every` (3 s), and one at once when he spots them, since spotting was ported.)

### Seats (ported)

| Piece | File | Does |
|---|---|---|
| Message | `sim/seats.h` | `Seat` (vehicle key or on foot, crew station); `SeatsMsg`: soldiers whose seat changed; `ISeats` |
| System | `sim/systems/seat_system.*` | The deciding game reads its soldiers' seats four times a second and sends each player what differs from what he was last sent. The receiver puts each soldier there - news at once, riders and soldiers not yet in place every step, everyone once a second - at most three tries a second apart per seat; a rider seated as the deciding game has him keeps no pending leave of this game's own. As versus deployment ends the host puts the joining player's soldiers where his game last had them |
| Engine | `engine/engine_seats.*` | the soldier's vehicle and station fields; the game's own board (soldier vtable) and unseat (vehicle vtable) calls, each only when the slot holds this build's function; whoever holds the station makes room |
| Sites | `offsets/gtmf.ini` | `code.seat_board`, `code.seat_unseat`; layout `human.vehicle/vehicle2/station/leaving/board_slot`, `techn.unseat_slot`, `seat.soldier` |

What changes from MiusPlayer: seats are a message of their own on the reliable channel (two seats: 7 bytes), sent per
player - a player who joins gets every seat without the others getting them again - and a seat from a game that does
not decide that soldier is refused. In the headless test (5% loss, a soldier moved every 50 ms, one game's own simulation
taking riders out, the other's about to) every soldier in both joining games and a late joiner sat as the host has him,
and the one a game could not seat was tried three times, not every step.

Not yet done: nothing has been run in the real game yet.

### Animation and guns (ported)

| Piece | File | Does |
|---|---|---|
| Message | `sim/pose.h` | `SoldierPose`: what the animation manager's record asks of a soldier (state, group of extra animations by name, one of it played, how it plays) and how he is turned (the direction he lies in, his lying body's angles, two headings); `GunAngles`: a vehicle's weapons' traverse and elevation; `PosesMsg` (state channel, newest wins); `IPoses` |
| System | `sim/systems/pose_system.*` | The deciding game reads its soldiers and vehicles at every network tick and sends each player what is due, most needed first: a soldier asked to do something else, then turned guns and drifted numbers (15 times a second at most), then anything not exactly as sent after a second and everything every three seconds - longest-waiting first within each, in packet-sized messages, within 30% of the line's rate. The receiving game holds back its own soldier code's animation orders for every soldier another game decides, writes the newest values into each before every step, and turns guns from the angles before to the newest over the time between two messages |
| Engine | `engine/engine_poses.*` | Hooks ten of the animation manager's setters in its vtable (each only when the slot holds this build's function; the group pick is called, not hooked); the manager is looked for again until it exists. On the 2026 layout how often a figure is posed stays each game's own (it follows the camera) |
| Sites | `offsets/gtmf.ini` | `code.anim_vtable`, `code.anim_fn<n>`; layout `anim.records/record_size/own_pose_rate/slot<n>`, `human.dir8/lie/heading1/heading2`, `techn.weapons`, `weapon.size/angles` |

What changes from MiusPlayer: one message for both, about 40 bytes a soldier instead of a fixed 104-byte record. What is
due is ranked rather than sent in list order, so a slow line still serves every unit and changed orders always go first,
within a byte budget instead of unpaced (saved up over the ticks, so that a share smaller than a message still gets one). Values from a game that does not decide that unit are refused, and stale ones
(stamp older than what is held) are dropped. Which soldiers are held back is recomputed every second and when the phase
changes. In versus deployment a joining player's own soldiers and guns go to the host, and the host takes them over as
deployment ends. In the headless test (5% loss, every soldier turning, every turret traversing at 0.5 rad/s), a joining
game showed 1.5% of soldiers in another state than the host. MiusPlayer measured 27-35% with each game deciding. Turrets
lagged 0.076 rad on average (latency plus one send interval). Once the soldiers stopped, every number matched the host's
exactly within five seconds.

A soldier or vehicle the player has not spotted (`SightSystem::other_sees`) is sent only when what it is asked to do
changes, and with the three-second repeat. Once he spots it, everything goes at once. In the headless test a soldier
turning for 6 s reached the player's game 62 times while spotted and twice while not.

Not yet done: nothing has been run in the real game yet.

### Spotting (ported)

| Piece | File | Does |
|---|---|---|
| Message | `sim/sight.h` | `SightEntry` {unit, levels a and b in thousandths, as the game keeps them}; `SightMsg`: what changed in a side's list (whole for a new player); `ISight` |
| System | `sim/systems/sight_system.*` | Host: when its own spotting has rebuilt its lists, builds the list for each side a joining player plays (its own side in co-op, the other in versus; each side built once however many play it) and sends each player, on the reliable channel, what changed since what he was sent. `other_sees(slot, unit)`: his own side's units always, an enemy while in his list and 20 s after. Joining game: holds the host's list and has its game use it; without a host it spots for itself again |
| Engine | `engine/engine_sight.*` | The visibility manager: builds a side's list from the targeting manager's contacts; on a joining game puts the host's list in place of its own side list before every tick (2024; the selected units' list emptied), or carries out the 2026 step itself with the host's list put in between the build and the states. The manager is looked for again until it exists; the engine's memory is read before the list's lock is taken |
| Sites | `offsets/gtmf.ini` | `code.visman_vtable/tick/step/build/states/show`, the step's constants `code.visman_zero4/half/short/long` (checked: 0.5, 2, 10); layout `visman.*`, `vrec.*` |

What changes from MiusPlayer:
- **Only changes are sent.** MiusPlayer resent the whole list in up to 32 unreliable parts at every build and every
  second, and a joining game used a list only once every part had arrived. Here each player gets only the changes, on
  the reliable channel. In the headless test (two joining games, 30 s, three enemies spotted or lost each half second),
  that was about 1.8 KB in all against about 43 KB for whole lists.
- **Exact levels.** The joining game holds exactly the host's levels, as the game keeps them.
- **Any number of players.** Each player gets his own side's list: co-op players the host's side, versus players the
  other. MiusPlayer handled the extra players separately.
- **Refused from anyone but the host.** A list from a joining game is not accepted.
- **Falls back without a host.** A joining game that loses its host spots for itself again.
- **Spotting drives the rates.** Pose and unit-state sending use `other_sees` for the slower rates MiusPlayer had for
  unspotted units.

Not yet done: nothing has been run in the real game yet. The 2026 step is MiusPlayer's transcription of the game's code,
not re-checked here.

### End of battle (ported)

| Piece | File | Does |
|---|---|---|
| Messages | `sim/endgame.h` | `EndEventMsg` (reliable): a side leaves (`Flee`), a player's ceasefire word (`Word`), a side's word as the host settled it (`Truce`, with every player's word as a bit per slot), the host's battle is over (`Over`: result, who left, the trigger, both sides' numbers). `SideNumbersMsg` (latest-only): versus sides' forces; `IEndgame` |
| System | `sim/systems/endgame_system.*` | The engine's hooks ask it before the trigger manager acts. A side leaves when the host's game decides, or in versus a player's own game for his side, or in co-op a player's own press of Withdraw; it is carried out everywhere with the same countdown. The host holds every player's ceasefire word: a side wants a ceasefire once every player who commands it does (in co-op the computer side then accepts), and every game sets each side's word through the engine's routines; once both sides want it the countdown is cut to 5 s. Only the host's game ends the battle; a joining game whose countdown runs out waits, then ends its battle with the host's numbers and shows the host's verdict from its side. In versus the host's count of both sides' force is every game's |
| Engine | `engine/engine_endgame.*` | Hooks the trigger manager's three routines in its vtable (each only when the slot holds this build's function), detours its evaluation, its end and the sides' adding-up; on a joining game writes the host's verdict and the scores it makes. Looked for again until it exists |
| Sites | `offsets/gtmf.ini` | `code.trigman_vtable/ai_truce/user_truce/flee/evaluate/end/sums/scores_own/scores_enemy`; layout `trig.*` |

What changes from MiusPlayer:
- **Any number of players.** A ceasefire needs every player's word, and the host settles each side's word; MiusPlayer
  handled two players. A player who leaves no longer holds the others' word up; one whose connection dropped does while his
  place is kept, and his word stands again when he is back.
- **The host counts both sides.** MiusPlayer took each side's force from the game of the player who commands it. All losses
  are worked out in the host's game, and a joining game that could not carry out many of its hits counted its side nearly
  whole: a ceasefire was then the host's total defeat. The log has both sides' force and ground when the battle ends.

What an operation makes of the battle (read in build 26834468; the same with and without the mods, all of it by the
host's game - MiusPlayer does not touch it either):
- **Victory or defeat does not move a battle group; the squares do.** At the end the battle names the holder of every square
  of the map, and the operation takes that over. While the battle runs, each side's weight on a square is its fit squads
  within 256 m, times the key points it holds there. A square passes to the side with at least 1.25 times the holder's
  weight, kept up for 20 s. Squads that retreat or have fewer than two men weigh nothing. Squares cut off from a side's rear
  pass to the other side at the end, and all of them do when a side withdraws.
- **A battle group stands on one square.** If that square is the enemy's at the end, it falls back to a free square of its
  side next to it; with none free, it is taken off the map, however few losses it had. So a ceasefire called while the
  enemy holds the square under attack is a failed attack.
- Seen on 2026-12-16 (Kolomak, saves from before and after): the tanks of the 219th brigade attacked a neutral square, the
  Germans held it when the ceasefire ended the battle, and all six Soviet squares next to it were taken.
- **Checked senders.** A side's withdrawal is accepted only from a game whose player commands that side, and a result
  only from the host.
- **Its own messages.** The events travel as messages of their own (50 bytes for the last word, with both sides'
  numbers) instead of 220-byte shot records.

In the headless tests:
- **Co-op ceasefire:** two of three words set no bits; the third set both sides' bits in all three games and cut the
  countdown to 5 s.
- **Co-op end:** a joining game whose countdown ran out waited. Every game showed the host's result, and the game that
  had guessed the enemy's force otherwise worked the same verdict out from the host's numbers.
- **Versus forces:** the joining game used the host's count of both sides (70, not the 99 it counted for its own).
- **Versus withdrawal:** the host's own wish for the Soviets to withdraw was not acted on. The Soviet game's withdrawal
  reached the host with the same countdown.
- **Versus result:** the joining game's result was 6 minus the host's.

### The AI commander and the gun crews (`sim/commander.h`, `engine/engine_commander.*`)

The game's AI commander (`i_aicolonel`) orders the "enemy" side of its own game about. In versus that is another player's
side, so it is off in every game, from deployment on (MiusPlayer `update_ai_commander`). Where the host's side has
computer-led allies (an operation) it goes on in the host's game for them only. A host who begins the battle alone has it back.
Co-op is as the game has it.

The second half is not in MiusPlayer. The game watches each gun's and vehicle's crew (`code.crew_watch`): with no able man near
for 60 s, a crew its own player does not lead has its orders cancelled and walks back. In the host's game that was the joining
player's crews. That time is kept at zero for the other side's squads, so they are treated as a player's. Known only in
`public_beta-26834468` so far.

The third was a rule of the game that FrontLink changed in versus, and it is out again (2026-12-17). A soldier who serves a gun
on foot runs from it when fire has suppressed him past 1.4 (of 1.5) and comes back below 0.7: the game's trace calls it "runs
from the enemy". 0.5.7 kept him at the gun (`[session] crews_hold`). That is the game's own rule, the same in a stock game, and
the players want the game's rules left alone: the mod only has to stop what a battle with two players does differently.
`code.soldier_ai` is still hooked, but only watched: the unit log notes the moment a crew member's mode changes.

The fourth is the commander's own deployment, and it is the one that was missing (0.5.7). When deployment ends the commander places
every formation of its side (`code.aicol_deploy`, once for each part of a formation; not from its step, so switching the step
off did not stop it). It orders some squads to conceal and switches two unit settings on for the units of many squads, picked
by chance by the squad's class: "AI control" and "AI maneuver". A player has both for his own units, and they are off unless he
turns them on. In versus the host's game did all that to the joining player's units; the host's log showed it as `the game
itself gave another player's units 2 orders (adv_game+2ea25, 3097f)`, both inside that routine. What the game does with AI
maneuver on, read from its code:
- a gun's crew walks to far ammunition crates and back whatever happens around it (the trips "by the AI maneuver"; otherwise
  only in the calm or when shells are low). The gun stays, and still counts as crewed: what the players reported;
- a squad that has no order goes back to its commander by itself (`ret2com`, which stays put with "the AI maneuver is off");
- a soldier moves as he sees fit (the game's own list of reasons not to has "no AI maneuver").
Now the deployment asks `commander_leads` like the step: another player's units stay where he put them, with his settings. The
log says `commander: its deployment was kept off N parts of formations it does not lead`. The two orders that switch AI
maneuver (38 and 39) travel to the host like the others; they were refused as unknown. A report records both settings of every
unit, and a gun's trips. **Not proven**: that every report of crews running was this. It is the only thing found that the mod's
battles do to those units and a stock game does not do to a player's. Known only in `public_beta-26834468`.

A rule that held every crew man near his gun whatever the reason was written on 2026-12-16 and taken out the same day: it
stood in the way of the game's own rules (trips for crates, leaving a broken gun) and treated the result, not the cause.

For reports, the host's log names the squads of each order it carries out for a player (`orders: ... squads`). It also names
every soldier who gets out of or into a vehicle or gun in the battle (`seats: ... changed places`).

`EngineOrders::count_engine_order` writes to the host's log how many orders the game itself gave another player's units, and
from which code: 0 (no line) is right in versus.

### What every unit did (`sim/unit_log.*`, `engine/engine_unit_log.*`)

Up to 0.5.6 a report had only totals of the units ("4 soldiers seated"). Nothing in it said what one gun's crew did, so the
reports of crews running from their guns could not be answered from it. Now every game notes, in a lane of its own in the recorder
(8 MB in memory, at most 3 MB of it in a report; never in the log file):

* twice a second, every soldier, gun and vehicle whose place, speed, condition, seat or game values changed
  (`unit hum_1a21 mode 1>5 place 0.3>6.1 pos 104.0,-50.0 v 3.0`), and the whole unit at first sight and every two minutes;
* once a second, every squad's mode and values (`unit squad_1a20 mode 1>4`), read in the hook of `code.crew_watch`;
* the moment `code.soldier_ai` changes what a gun's crew member does, with all his values (`the game changes his mode 1>5: ...`);
* every order the game takes (`order: move at 812,-340, this player's, Germans: squad_1a20(h0,h1,t5)`): this player's, another
  player's carried out here, or the game's own with the code it came from.

The log itself says when a man who serves a gun is more than 8 m away from it, and when he is back (`gun crews: hum_1a21
(Germans, place 2 of tec_1a25) is 9 m away from the gun he serves`).

A crew that runs while it still counts as the gun's is seen here: the men keep their seat, and `code.soldier_ai` goes on deciding
for them. Who is such a man is `CrewSeats`: one that routine ran for in the last 1.5 s, or one who was at this gun and stands 3 to
300 m from it with the seat still his. (The game has two ways to step a man with a seat, and only one of them runs the routine:
`x2fda` 0 is the other.) Where FrontLink itself held him at the gun in that step, the line says so, with his suppression and
flight as they were before. Their lines have the mode, the distance from their place (`place`), where they are going (`to_x`, `to_z`: every mode has
a point of its own, and the game copies the one of the mode) and the values the mode is chosen by. Both games note their own.
That mattered for these men: **up to 0.5.7 a joining game was never shown where the men at guns stand**. Their places were sent
like everyone's, but `EngineWorld::write_transform` refused everybody with a seat, a loaded state keeps the place it found, and the
drift check passed over them. So each game moved them by itself, and they could stand in different places in the two without a line
about it (reported 2026-12-16: "the units are not there where host has them"; the joining game's own check saw one unit off).

A man with a seat is one of two things (`game/world.h`, `seat_places`). Inside a vehicle the game does not step him: adv_physic's
step of a soldier (0x7d5f0 in 26834468) leaves at once when his byte `human.own_step` is 0, his seat places him, and his own place
is parked off the map. At an open place - a gun's crew, the seat's flag 4 - the byte is 1 and the game steps him like a man on
foot: `code.soldier_ai`, then his movement. Now only the first kind is left to his seat. A gun's crew is written where the
deciding game has it, and the drift check counts it - in every phase since 0.5.9 (0.5.8: the battle alone, see below). A place
off the map is never written into a man with a seat. The byte is used only when it reads as it must on the battle's own soldiers (`own_step_fits`: nothing but
0 and 1, and 1 for nine in ten men on foot); the log says which: `world: N soldiers have a seat at an open place ...` or
`world: the mark of a man the game steps does not read as it must here`. `[session] crew_places = 0` turns it off.
**What 0.5.8 left, measured in the report of 2026-12-18 (0.5.8 in both games, operation, versus).** A game keeps the other
side's units at one place off the map (16384, 16384) until their player's deployment comes in. Men on foot and vehicles were then
written to his places (255 of 255 men on foot were on the map when the battle began). Men with a seat were refused, as always
before the battle. For the men inside vehicles that does not matter: their seats put them right as the battle starts. The gun
crews stayed in the corner: all 23 men of the joining player's three Pak 40 were 22.2 km from their guns in the host's game when
the battle began, and the 34 men of the host's guns likewise in the joining game. In the joining game 0.5.8 put the host's crews
at their guns 0.03 s into the battle (the host decides them, and has them there). In the host's game nobody did: its own copies
of the joining player's crews set off for their guns at a run (2.6-2.9 m/s, heading -0.66, -0.75), and their places, being off
the map, were refused in the joining game. There, 20 of the same 23 men left the guns they stood at 0.6 s later, on the same
heading at the same speed: his crews "run", the guns stay and count as crewed. (Which message carries the run over is not
looked up: a loaded state or the animation. With the host's men at their guns there is none to carry.)
So crew places count from deployment on now (`TransformSystem::on_start`, `on_phase`). The men inside vehicles are left to
their seats as before - that, not the gun crews, is where the two games disagree in deployment and where the crash came from.
0.5.9 is not tried in a game. Not proven that the reports on 0.5.6 were this too: its logs have no place of any one man.

The game's values are the fields listed in `offsets\gtmf.ini`, `[record.man.<build>]`, `.vehicle` and `.squad`: one more is a line
there, not a new build. A value of 0 is left out of a whole line. Only read. Names with an x are offsets whose meaning is not known yet. Listed for
`public_beta-26834468`; other builds note places, speeds, conditions, seats and orders. The game has a "gun crew trace" of its
own, but it is compiled out of the released build (its switch always says no). `[report] units = 0` turns it all off.

A battle runs in a program of its own, so as that program ends, its recording goes to `out\frontlink_last_battle.log`
(cleaned as a report is). A report made in the menus within 30 minutes has it, its times turned into that program's.

Sites: `code.aicol_step/group_a/group_b/enemy_groups/squads`, `code.crew_watch`, `code.soldier_ai`; layout `aicol.*`, `crew.*`,
`human.suppression`, `human.runs_from_gun`.

### End of battle: not yet done

The Withdraw button's own press (`EngineEndgame::set_manual`) needs the menu hook, which comes with the UI;
until then a co-op joining player's Withdraw is not acted on. MiusPlayer also closed the menu over the statistics (UI).
The ground as it stands at the end goes before the host's result (see Ground below). Nothing has been run in the real game
yet.

### Ground (ported)

| Piece | File | Does |
|---|---|---|
| Message | `sim/ground.h` | `GroundMsg` (reliable): the cells that changed hands, by gap from the one before, each naming one of the message's holders; `IGround` |
| System | `sim/systems/ground_system.*` | Host: reads its cells four times a second and sends each player what changed since what he was sent (a player who joins: every cell); `flush` sends at once. Joining game: holds the host's cells and has its game make each change through the capture before every step; while connected its own captures are left to the host; without a host it takes its own ground again. The end of battle flushes the host's last changes before its result, and a joining game takes them before working out its own |
| Engine | `engine/engine_ground.*` | Detours the trigger manager's capture: a following game's own capture goes through only when it confirms the holder (else the cell's own capture starts over). The host's changes are made through the same capture, without the reward (the unit is the host's), and written when the side has broken |
| Sites | `offsets/gtmf.ini` | `code.trigman_capture`; layout `trig.cells/cell_count/changes`, `cell.*` |

What changes from MiusPlayer:
- **Smaller messages.** MiusPlayer sent a 220-byte record for every block of 32 cells with a change; here only the
  cells that changed are sent, about 19 bytes for four.
- **Per player.** A player who joins gets every cell without the others getting them again.
- **Host only.** Cells sent by a joining game are refused.
- **Falls back without a host.** A joining game that loses its host takes its own ground again.
- **Maps must match.** A joining game whose map has another number of cells keeps its own ground, and says so.

In the headless test (5% loss, 400 cells, the host's scan and both joining games' own scans capturing at random for
30 s):
- **Matching:** every cell in both joining games and in a late joiner was held as on the host. Game 1 matched the host
  99.6% of the time.
- **Own captures:** game 1 left 380 captures of its own to the host.
- **End of battle:** a capture the host made in the very step its battle ran out had reached the joining game when it
  ended its battle.

Not yet done: nothing has been run in the real game yet.

### Map objects (ported)

| Piece | File | Does |
|---|---|---|
| Message | `sim/mapobj.h` | `ObjectsMsg` (reliable): damaged objects as the host has them, each named by its map cell and id (the same in every game): state, damage level, health, and its place only when it has been moved; `IMapObjects` |
| System | `sim/systems/mapobj_system.*` | Host: an object hit is looked at every 0.1 s for 3 s, and the whole pool is passed over every 2 s, a part each step (what changes without a hit, like a tank bending a tree); a damaged object that changed goes to every player, and a player who joins gets every damaged one. Joining game: hits no object of its own while connected and makes each of the host's states; an object not yet as far as the host's is tried again every 0.25 s (1 s after a collapse, so a ruin still settling is not hit twice); without a host it hits its own objects again |
| Engine | `engine/engine_mapobj.*` | Detours the orender's object hit: a following game's own hits are dropped, the host's game notes every object hit. A building the host has further collapsed gets a hit strong enough to take it down a level (the game puts the same ruin in its place) and its stored leftover energy is dropped; another destroyed object is hidden and marked destroyed; a bent one gets the host's matrix, its model placed and bounds worked out again; health is lowered to the host's |
| Sites | `offsets/gtmf.ini` | `code.orender_vtable/hit/bounds`; layout `or.*`, `obj.*`, `otype.*`, `scene.slot_place` |

What changes from MiusPlayer:
- **A building catches up.** The game collapses a building one damage level per hit; MiusPlayer sent every damaged
  object again every 10 s so a building more than one level behind went on. Here a joining game keeps the host's state
  and tries again until its object is as far, so nothing is sent again.
- **Smaller messages.** An object's place goes only when it has been moved: a ruin is 11 bytes, a bent tree 59 (MiusPlayer:
  60 bytes an object, 220 bytes a record).
- **Per player.** A player who joins gets every damaged object without the others getting them again.
- **Host only.** Objects sent by a joining game are refused.
- **Falls back without a host.** A joining game that loses its host hits its own objects again.

In the headless test (5% loss, 20,000 objects, every game shelling objects at random and the host bending trees without a
hit, 30 s):
- **Matching:** all 646 objects damaged on the host were the same in both joining games, with no building a level beyond
  the host's. Game 1 had the host's state 97.7% of the time.
- **Catching up:** game 1 tried objects again 302 times (buildings several levels behind) and gave none up.
- **Own hits:** game 1 left 450 hits of its own to the host.
- **Traffic:** the host sent 1,338 states, 33.5 KB, where MiusPlayer's records and 10-second resends would have been
  about 420 KB.
- **Late joiner:** every damaged object was as on the host within 10 s.

Not yet done: nothing has been run in the real game yet. A joining game finds each object by its map cell and id; a map
that differs leaves those objects as they are (counted as not found). Burning (state 0x20) is sent, but fires are their
own port.

### Fires (ported)

| Piece | File | Does |
|---|---|---|
| Message | `sim/fires.h` | `FiresMsg` (reliable): the fires on open ground the host's game started, each as the game's own description bit for bit (place, flags, numbers) with the start's last argument, the effects' names once per message; `IFires` |
| System | `sim/systems/fire_system.*` | Host: every network tick the fires its game started go to every player, in one message. Joining game: starts no fire of its own on open ground while connected and in the battle; starts the host's before the next step, in the host's order; a fire that arrives when it is not in the battle is not started. Without a host it burns its own fields again |
| Engine | `engine/engine_fires.*` | Hooks the fire manager's start in its function table: a fire on open ground (tied to nothing) is noted on the host (from any thread) and dropped on a following game; one tied to something (a burning vehicle's) is each game's own. The host's are started through the original with the effect names kept for the battle |
| Sites | `offsets/gtmf.ini` | `code.fireman_vtable/start`; layout `fire.*` |

What changes from MiusPlayer:
- **One message a tick.** A fire wave goes as one message with the effects' names once: six fires are 263 bytes
  (MiusPlayer: a 220-byte record each).
- **Started before a step.** The host's fires are started on the game's thread before the next step, in the host's
  order, not when the message arrives; one that arrives outside the battle is not started.
- **Host only.** Fires sent by a joining game are refused.
- **Falls back without a host.** A joining game that loses its host burns its own fields again.

In the headless test (5% loss, a fire wave every 0.5 s in every game for 30 s):
- **Matching:** both joining games burned the host's 203 fires, the same and in the same order.
- **Own fires:** game 1 left 216 fires of its own spread to the host, and kept its 6 burning-vehicle fires.
- **Traffic:** 18.5 KB for 414 fires sent (MiusPlayer: 88.9 KB).
- **Outside the battle:** a game not in the battle started none of the host's fires.

Not yet done: nothing has been run in the real game yet. A player who joins during a battle does not get the fires
already burning: the fire records' layout (when a fire has burnt out) is not known yet. How long a fire burns is the
engine's own in each game, from the same start.

### Trenches and craters (ported)

| Piece | File | Does |
|---|---|---|
| Messages | `sim/trench.h` | `DigsMsg`: a squad's dig as its owner's game made it (dig-in settings, kind, the place given, where the squad's leader stands, the manager's random state, and the generator call it made or that it made none). `StampsMsg`: trenches stamped outside a dig. `CratersMsg`: craters with everything that went into them. All reliable. `ITrenchPolicy` (the hooks ask it), `ITrenches` |
| System | `sim/systems/trench_system.*` | Digs: a game digs for a squad while it builds its battle, offline, or when it owns the squad (the host's game; in versus deployment the game of the side's player); the owner's dig goes out and the others carry it out from its values. The host checks that a joining game's dig is for one of that player's own squads, and passes it on to the others. Stamps outside a dig and craters are the host's. A player who joins gets every placement dig in order, every stamp and every crater. What arrives while this game builds its battle waits until it is built |
| Engine | `engine/engine_trench.*` | Detours the trench manager's dig, generator and crater, installed when the battle starts to be built. A dig carried out for another game makes exactly the owner's generator call (and stamps it even where this game's own tests would not). A stamp made on the host's word is not made again when this game's own battle asks for it; a crater this game made before connecting is not made twice |
| Sites | `offsets/gtmf.ini` | `code.trench_dig/gen/crater/pack_vtable`; layout `trench.*`, `squad.leader`, `squad.dig_*`, `squad.user` |

What changes from MiusPlayer:
- **Any number of players.** MiusPlayer's two games each sent the other their digs, stamps and craters. Here the host's
  game passes a joining game's digs on to the others, and the stamps and craters go from the host to everyone.
- **Checked senders.** A dig is accepted only from the game whose player owns the squad; stamps and craters only from
  the host.
- **Waits for the battle.** What arrives while a joining game is still building its battle is carried out once it is
  built, so the game's own first digs do not undo it.
- **Smaller messages.** A squad's dig is about 65 bytes (MiusPlayer: a 220-byte record).

In the headless tests:
- **Versus deployment:** each game placed its own squads six times. Both games ended with the same 26 trenches and the
  same squad records; each dropped its own digs for the other side's squads.
- **Versus checks:** a dig the joining game sent for one of the host's squads was refused.
- **Versus craters:** the joining game dropped its own 40 and made the host's 41 with the same shapes, skipping one it
  had made itself before connecting.
- **Co-op operation:** the joining game stamped the 12 trenches the operation brings on the host's word and left out its
  own 12 later calls for them.
- **Late joiner:** a player who joined after the battle began had the same 32 trenches and 20 craters as the host.

Not yet done: nothing has been run in the real game yet. The joining game's own stamps outside a dig are not sent to the
host (MiusPlayer exchanged them both ways): the host's ground is the one that counts. `squad.leader` and the trench
manager's fields are MiusPlayer's for every build, not re-checked here.

### Battle statistics (ported)

| Piece | File | Does |
|---|---|---|
| Message | `sim/stats.h` | `StatsMsg` (reliable): the host's statistics events, numbered: a hit (its record, the descriptions by number, the part struck as hits.h has it), flags OR-ed into a record, two counters, a kill (killer and victim by key); `IStatistics` |
| System | `sim/systems/stats_system.*` | Host: every network tick its game's events go to every player, numbered; it keeps all of them, and a player who joins gets the log and takes those he has not had. Joining game: while connected and in the battle it makes no statistics of its own; it makes the host's in number order, each once, with the descriptions in its own numbers. Without a host it counts its own again |
| Engine | `engine/engine_stats.*` | Hooks the statistics object's five slots in its function table: the host's game notes each call (from any thread), a following game drops its own. The host's are made through the original routines, the hit record rebuilt with this game's description pointers and the victim's part in this game's numbering |
| Sites | `offsets/gtmf.ini` | `code.statistic_vtable/hit/flags/count/kill/count2`; layout `stat.*` |

What changes from MiusPlayer:
- **A hit in one message.** MiusPlayer sent a hit's record as two 220-byte records that had to arrive in a row; here
  a hit is one event, and a hit, its flags, a counter and a kill are 58 bytes together.
- **Numbered.** Each event has a number: a joining game makes them in order and each once, even when it gets the log
  again after a new connection.
- **A player who joins late** gets the battle's statistics so far (MiusPlayer's joining game had only what came after
  it connected).
- **Host only.** Statistics sent by a joining game are refused.

In the headless test (5% loss, 20 s, every game's own routines telling its statistics, the joining games numbering the
descriptions otherwise):
- **Matching:** both joining games ended with the host's 105 hits (ammunition in their own numbers), its kills,
  counters and flag records.
- **Own events:** game 1 dropped 400 events of its own.
- **Missing units:** a kill of a unit the joining games do not have was counted as missing and skipped, and the events
  after it still went on.
- **Traffic:** 16.5 KB for 1,200 events sent (MiusPlayer: about 300 KB).
- **Late joiner:** a player who joined after 20 s had the same statistics as the host.

Not yet done: nothing has been run in the real game yet. A game that loses its host and comes back counts its own
events while it is away, then takes the host's it missed: those moments are counted twice. The hit record's other
fields go as they are (MiusPlayer's rule); only its two description pointers and the part struck are translated.

### Steam transport (ported)

| Piece | File | Does |
|---|---|---|
| Transport | `net/steam.*` | `SteamTransport`: an `ITransport` over `ISteamMessages` (send, receive, accept, close). A host accepts anyone; a joining game takes datagrams from its host only. `MultiTransport` puts UDP and Steam under one session, routed by address kind. Rich-presence texts and `+fl_join=steam:<id>` |
| Addresses | `net/transport.*` | `steam:<64-bit id>` is an address like `ip:port` |
| Engine | `engine/steam_api.*` | The game's own `steam_api64.dll` (already started by the game): ISteamNetworkingMessages v002, friends' rich presence for hosts, Steam's "Join game" (callback 337), and the host's invite dialog (`ActivateGameOverlayInviteDialogConnectString`, used only when the DLL has it) |

What changes from MiusPlayer:
- **One session for both.** A host listens on UDP and Steam at once; a joining game uses whichever its address says.
  MiusPlayer had a separate path per transport.
- **Current Steam API.** ISteamNetworkingMessages (relayed, NAT-free) instead of the deprecated ISteamNetworking.
- **Strangers stay out.** A joining game refuses every datagram that is not its host's; datagrams over 1,200 bytes are
  refused before they reach the connection layer.

### Lobby, overlay and the launcher (ported)

| Piece | File | Does |
|---|---|---|
| Messages | `sim/lobby.h` | `LobbyMsg` (mode, sides, who is ready, a battle running), `LobbyWishMsg`, `LaunchMsg` / `LaunchAckMsg`, `HelloMsg` / `VersionsMsg` (every player's FrontLink version); `ExtrasPack` (an operation battle's ground files); safe names; the battle's identity from the game's command line |
| Problem reports | `core/recorder.*`, `core/zip.*`, `sim/report.*`, `sim/systems/report_system.*` | Every log line (the detail level too) kept in memory for the last minutes; once a second a sample of the line (net detail, drift checks, clock, frame rate, messages by type, packets lost and resent). A report (F8, REPORT, or a player's `MSG_REPORT_REQUEST`) makes the host take its own recording and ask every player (`MSG_REPORT_ASK`); each answers (`MSG_REPORT_ANSWER`, with its clock offset to the host's) and sends its cleaned recording as a file. One stored zip: `report.json`, `summary.txt`, one log per game. `tools/report_view.html` lines them up on the host's clock; `tools/report_server/` (a Cloudflare Worker) receives uploads. A game that crashed cannot answer: see "A crashed game's data" below |
| Finding games | `net/probe.*`, `net/endpoint.*` | `HostProbe` asks hosts (an address, or broadcast on the LAN) with `PK_INFO_REQUEST`; `NetServer` answers `PK_INFO` (`HostInfo`: version, build, players, game type, password, closed), never bigger than the question, at most 64 a second. `NetServer` also bans (player id and address) and closes the game to new players (`RejectReason::Locked`; a dropped player still resumes) |
| System | `sim/systems/lobby_system.*` | Host: the lobby's state to every player; a battle started in its menu goes to every player in the menu (description and ground files on the bulk channel) and is acknowledged; a player who joins while it runs gets it too. Joining game: turns the description round for versus, starts the battle through `ILauncher` |
| Setting the battle up | `sim/battle_setup.*`, `engine/engine_menu.*` | The lobby as the hub: CHOOSE THE BATTLE opens the game's Skirmish (its entry `menu_skirmish`), Missions or Operations screen (the screen switch `menu_screen_switch`, screens 3 / 2) from the main menu. `SetupHub` (pure, tested) turns the menu's screen and the Skirmish screen's setup (sides, size, hour: `opmenu.skirmish_setup` / `skirmish_spec`) into the lobby's game type and `place` line every player sees, and brings the lobby back when the host leaves a setup screen for the main menu, and in every game at the main menu after a battle (`FL_FROM_BATTLE`). Both code sites are `optional`: an unknown build without them still runs, and the host opens the screen himself. A player's side in a mission (`turn_for_side`; in a skirmish the host only reads the wish: he picks the sides, lobby.h): his YOUR SIDE goes to the host (`MSG_LOBBY_SIDE`), and when the host's mission does not give it him, the host turns its battle file round at its program start (`on_program_start`) before its battle program reads it. The host's skirmish options (`SkirmishChoice`: side, size, hour) go into the profile's Skirmish setup (`ccombat.cfgpack`, `i_opgame:opgame`, numbers only, `BattleFile::set_number`) as CHOOSE THE BATTLE opens the screen. The screen reads that only the first time in a run of the game, so they are also put on it directly once it is up (`EngineForce::apply`) |
| The joining player's squads | `sim/force.*`, `sim/systems/force_system.*`, `engine/engine_force.*` | Versus skirmish. The Skirmish controller has two tables of 32 entries (0x84 bytes: squad name, gun or vehicle name, experience): the player's own and the other side's, which `force_draw` fills at random as the battle starts. The host tells every player the battle being set up (`MSG_FORCE_BATTLE`: sides, date, size; from the screen, or from the profile before it is open). CHOOSE opens the player's Skirmish screen, `EngineForce::set_up` sets it to that battle with the game's own rebuild and redraw, and keeps it there; his Start is taken (`take_force`, in the Skirmish entry's hook) and the own table goes to the host as names (`MSG_FORCE`). After `force_draw` the host's game writes them over the drawn table. Each name is looked up in the game's sorted lists of what that side has at that date; an unknown squad is left out, and if none is left, or the sides changed, the drawn ones stay (logged). A date or size changed after the picking keeps them: squads without room (`picks_for`) or unknown at that date stay out, and both lobbies say so. His screen's picks are cleared only when the sides change. Older games ignore both messages |
| Overlay logic | `ui/ui.*` | Pure: the menu entry; one MULTIPLAYER page drawn as the game's GAME SETTINGS / CONTROLS tables (sections HOST GAME and JOIN GAME, one open at a time; values changed by clicking them); Steam friends; the lobby in the same table (players with their FrontLink versions; host: KICK / BAN, new players welcome or kept out, COPY the address, Steam INVITE; the lobby's chat); the JOIN GAME list of found games; the player panel (F11 docks it), chat (Enter), the ceasefire button under the ESC menu. Draws through `IDraw`, acts through `IUiActions`; tested headless |
| Drawing | `ui/overlay_d3d.*` | `Overlay : IDraw` with D3D11 (the swap chain at `render.swap_chain`, else found by scanning) or D3D9; text by GDI into cached textures; the device's state saved and restored |
| Game letters | `ui/game_font.*` | The game's typewriter font (its menu entries'), read once and read only from `data\common\loc_<lang>\packed_data\data_loc.flatdata` (AZP3 pack, entry `font_typer_big_fnt`, ATF1 + DXT5); the letters found by the blank columns between them. `IDraw::typed` draws with it, the UI font if it is missing or the text has letters it lacks |
| Preview | `tools/ui_preview.cpp` | The same `Ui` drawn with GDI+ into PNG files, to check a layout without the game |
| Input | `ui/input.*` | Polled keys and mouse; while the overlay has the input the game gets none (IAT hooks on the four user32 calls in the game modules, a window-procedure subclass) |
| Game | `engine/game_shell.*`, `engine/engine_menu.*` | The profile, the battle description file, starting programs; base_shell's `CreateProcessA` caught so the host's battle reaches every player first; the ESC menu (open, close) and Withdraw (`menu_box_result`) |
| The host's start, and who it waits for | `sim/systems/ready_system.*`, `engine/engine_menu.*` | Pure: whose game a battle's start (`start_blocker`) and a phase's end (`press`, `step_due`) wait for; then the host's word is enough. Each game says which phase it is in and whether its player has finished (`MSG_PHASE_READY`), the host tells everyone who is waited for (`MSG_PHASE_WAIT`). The host's program hands its players' ids to the next one (`FL_SESSION_PLAYERS`), which waits for them while they load (`[session] wait_for_players`). Engine: the battle's Start (`interf_start_action`, `interf_start_key` and box 3 in `menu_box_result`, all or none) and the Skirmish screen's start (`menu_skirmish`) detoured. A FrontLink older than these messages is not waited for in a battle |

How a battle starts: the host clicks the battle in its menu as always. It goes on once every player's game is in the lobby
(the Skirmish screen's start is held; an operation's map takes no clicks; anything else is held at the program start for
at most `launch_wait`, then the lobby comes back instead). Its game catches the start of the battle program,
sends the description (and, in an operation, the ground's damage files) to every player in the menu and waits until
they have it (`[session] launch_wait`, 30 s). Each joining game writes the files and starts its own battle program with
the session in its environment (`FL_SESSION_*`), which connects to the host's battle program - with
`first_connect_patience` it keeps trying while the host is still loading.

What changes from MiusPlayer:
- **No separate launcher program.** MiusPlayer's joining game started `mp_join.exe`; here the game's own program starts
  the battle and the session follows it through environment variables.
- **The battle reaches everyone.** Every player in the menu, not one, and a player who joins later still gets it.
- **Overlay logic without the game.** Every screen, click and key of the overlay is tested headless.
- **Withdraw** in the ESC menu goes through the shared end of battle (the missing piece of that port).

### A crashed game's data (`engine/crash_dump.*`, `sim/systems/report_system.*`)

A report gathers the recordings of the games that are running. A game that crashed is not: its recording went with it, and
its dump stayed on its player's PC. On 2026-12-18 the joining player's game crashed twice in one battle, and the report
made afterwards had the host's side alone.

- **The dump** (`out\frontlink_crash_<program>_<date>_<time>_<pid>.dmp`): the threads' stacks, the modules, and the memory
  the crash's registers and its fault address point at - four pages before and eight after each, as far as that is one
  piece of readable memory (`MiniDumpWriteDump`'s memory callback; should that fail, the dump is written again without).
  Stacks alone named the place of those two crashes - the game's spotting code reading (1.0, 0.0) where a pointer belongs,
  in a list of 0x68-byte records and in one of 0x30-byte contacts - and not what else was written there.
- **The recording** (`<the dump's name>.log`): the recorder's last minutes (`[report] minutes`), cleaned as a report's
  part is, written by the crash handler after the dump. The recorder is taken with a try-lock (the crash may be in the
  thread that holds it) and the whole step runs under a structured exception handler: a second fault ends it and nothing
  else. `[report] record = 0`: none. The newest 5 dumps are kept, each with its recording.
- **To the host.** Five seconds after joining, a game looks in `out\` for the dumps of its two newest crashes of the last
  two weeks and their recordings, less what `out\frontlink_crash_sent.txt` names. By `[report] share`: sent at once
  (yes), left where they are (no), or the player is asked in the box a report's question uses (SEND / ALWAYS / NO; not
  answered for three times the report's wait: asked again in the next game; NO: not asked about these again). They go as
  files (`crash_file_id`, 0x53 in the id's top byte), a recording before its dump. The host checks the name - nothing but
  `frontlink_crash_` + letters, digits, `_` + `.dmp` or `.log` passes, since it names a file on the host's PC - cleans a
  recording once more and keeps each as `out\frontlink_reports\frontlink_crash_from_<player>_<rest of the name>` (24 MB a
  file at most, the newest 20 crashes). A host up to 0.5.9 takes the file and drops it.
- **The unit list.** `EngineWorld` reads the game's object list into its own table of units when the list's length
  changes. A list of the same length is not always the same list; a place written through the pointer of an object the
  game has let go lands in whatever has that memory now. So `object_of` looks whether the list still has the object at
  the index it had it, and reads the list again if not (at most 20 times a second; the log counts them). This is a guard
  put in on the two crashes above without knowing that it is their cause.

### Operations (ported)

| Piece | File | Does |
|---|---|---|
| Saves | `sim/opsave.*` | MiusPlayer's opsave.h, every read bounds-checked: `mirror` (a copy for the other player: his side 'USER', what he knows of the host's groups), `merge_turn` (his moves into the host's save, three-way; either way round), `all_player_led`, `restore_tags`, what he has identified kept between turns, counterpart operations |
| System | `sim/systems/operation_system.*` | The turn protocol with epochs: the copy to the other player, "next turn" for two (no clock), his save fetched, merged, the turn carried out, the tags put back, a new copy. Through `IOperationAccess`; state across restarts in `OpCarry` and notes |
| Engine | `engine/engine_operation.*` | The operational map (`opmenu.*`), the game's save routine (`op_save`), the next-turn control and its worker (`op_next_turn`, `op_turn_worker`) detoured, the operation program restarted on a save |

What changes from MiusPlayer:
- **Pure and tested.** The whole turn - offer, both done, moves fetched, merge, end of turn, tags back, the next copy,
  a copy to look at while battles are fought - runs headless with two games on a lossy line.
- **Bounds-checked saves.** A save from the other PC can no longer make the merge read or write past its end.
- **"Undo changes" goes back to the same turn.** The game takes it from `<operation>.opsave_`, which a reload left as it was -
  another turn's, or the player's own older operation, his side then led by the computer. Both files are written now.
  Read in `adv_opgame.codelib` of 26834468: `do_og_revert` (0x37530) closes the operation and loads it again in the same
  program (0x31f10 with its fifth argument set; the loader 0xffaa0 then takes `.opsave_`). The game writes that file in two
  places only (0x10dbd0): when its own turn machine (0x88000) comes back to phase 0, and at the end of a new operation's
  start. Loading a save does not write it, and a joining player's game never runs a turn of its own. What his old file
  held in the 0.5.4 report is not known (that version logged nothing about it). Not tried in a game since 0.5.6.
- **The tags go back when the turn is done**, not after a fixed 6 s. Done means the save has a new turn, or its turn
  phase has changed. It is checked every 2 s, for at most 90 s.
- **A battle may start before that.** Its description then has both sides under `USER`: the host's game takes the other
  side's squads out of his command before anyone reads it, and the tags go back on the map after the battle.
- **One protocol.** The map's copies and moves use the same file transfer as everything else.
- **A restart is announced.** Loading a map ends the program and starts the next one. Before that, the game tells the other
  side (`Session::going_away`: `PK_AWAY` from a joining game, the host's goodbye from a host) and both close their Steam
  session. The slot is kept as for a lost line. Without it, Steam held the dead session for some 10 s and the new program did
  not get through until then.
- **No map twice, none behind an old one.** A player who comes back says which map he is on before the host sends one (at
  most 5 s); a newer state of the operation stops an older one still on its way (`MSG_FILE_STOP`); a big file waits (at most
  3 s) to hear whether the other game takes it packed.

In the headless test: the other player's two orders and his group's move reached the host's turn, the host's own move
stayed, nobody's command tags were taken by the other, the host's ally stayed the computer's, and after the turn the
groups his side had fought were identified for him on the next copy.

Not yet done: nothing has been run in the real game yet. Operations are for two players (the host and the first other
player). The other side's intelligence finds (MiusPlayer's ability-pass hook) are not kept; only groups that fought are.
After a battle a joining game goes back to the menus, not to the host's operation (the game's own program start is caught),
and gets the next copy from there. A copy to look at takes no clicks.
### Planned additions beyond MiusPlayer

* **Drift reports** (`sim/systems/drift_system.*`, `sim/drift.h`; done): every 10 s the host sends each joining game,
  per group of 32 units by manifest index, a mask of the units that stood still for 3 s and a hash of their places
  rounded to 1 m (`MSG_DESYNC_PROBE`). A joining game hashes the same units; for a group that differs it asks
  (`MSG_DRIFT_ASK`), gets the host's exact places (`MSG_DRIFT_DETAIL`) and logs each unit more than 1 m off, or
  missing, as a `drift:` line with both places. Three seconds after a probe it tells the host what came of it
  (`MSG_SYNC`: units checked, out of place, missing, whether unit states are taken over). Both games show it: the
  player panel's detail (hover it) always, the status line when units were out of place twice in a row. Soldiers seated
  on a vehicle are left out (their seat places them).
* **A vehicle put more than 1 m off in one step takes its wheels along** (`TransformSystem::carry_distance`,
  `IWorld::place_unit`; done): a player who has just joined, a line that was gone. MiusPlayer moves the wheels only for
  units put back after deployment; left behind, they throw the vehicle about.
* **Interest management for versus** (done): `TransformSystem::shown_to` leaves out an enemy the receiving player's side
  has not spotted (SightSystem::other_sees, which counts 20 s after losing sight). His game keeps the unit where it
  was last seen. Anti-wallhack by construction. Before the first sight list everything is sent.
* **Byte patterns for unknown builds** (done; all 78 sites, made from public_beta-26834468): with `[database] auto_unknown_build` (default on),
  an unknown build runs when every code site of every loaded module has a pattern that matches exactly once and its
  expect bytes; otherwise FrontLink stays out. Field offsets come from `fallback_layout`. A moved field is not found
  that way, so the layout is checked on live units 5 s into a battle (`game/layout_check.*`, `EngineWorld::check_layout_now`).
  Each unit's rotation must be a rotation and its inverse the transpose, and its place, speeds and condition must be
  plausible. On an unknown build that fails it, FrontLink writes no unit places or condition. On a known build the
  result is only logged.
* **Host migration** is out of scope: the host's simulation is the truth.
