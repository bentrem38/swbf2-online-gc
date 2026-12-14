# Galactic Conquest script map

How the stock Galactic Conquest (GC) shell scripts work, read from the Steam
`shell.lvl` (scripts disassembled with `tools/luadis50.py`). This file is a
description in our own words; no game code is copied here.

All GC screens live in the **shell** Lua environment. Every screen is a table
named after its file (for example `ifs_freeform_main`) and is created with
`NewIFShellScreen` and `AddIFScreen`. Wrapping a function means replacing
`ifs_freeform_main.MoveFleet` (or similar) in `gct\scripts\shell.lua`, which
runs after all of these tables exist.

GC is built around **exactly two teams, 1 and 2**. The code finds the other
team as `3 - team` everywhere, so more than two factions would need a rewrite.

## Screens

| Screen | What it is |
|---|---|
| `ifs_freeform_pickscenario` | Choose a GC scenario (Clone Wars, Galactic Civil War, custom...) |
| `ifs_freeform_customsetup` | Custom GC options |
| `ifs_freeform_start_<x>` | Starts scenario `<x>` (`rep`, `cis`, `cw`, `all`, `imp`, `gcw`, `custom`): picks the era init and the starting planets and fleets (random) |
| `ifs_freeform_init_cw` / `_gcw` / `_custom` / `_common` | Galaxy data: faction codes (`teamCode`), planets, lanes, planet values, battle modes per planet |
| `ifs_freeform_sides` | Local split-screen: each controller picks a team |
| `ifs_freeform_main` | The galaxy map and **all shared GC state**; holds the core functions listed below |
| `ifs_freeform_fleet` | A human player's turn: select fleets, move, build fleets, open the purchase tabs |
| `ifs_freeform_purchase_unit` | Buy unit classes |
| `ifs_freeform_purchase_tech` | Buy and equip bonuses (tech cards) |
| `ifs_freeform_ai` | The computer team's whole turn (buys, builds, moves) |
| `ifs_freeform_battle` | "A battle will happen here" screen after a fleet reaches an enemy planet or fleet |
| `ifs_freeform_battle_mode` | Pick the game mode (conquest, CTF...); **the defender picks** when the defender is human |
| `ifs_freeform_battle_card` | Each side picks a bonus for the battle (attacker, then defender), then the battle launches |
| `ifs_freeform_result` | Battle result shown back on the map |
| `ifs_freeform_summary` | End-of-turn overview; accepting it ends the turn |
| `ifs_freeform_end` | Campaign won or lost |
| `ifs_freeform_menu` | Pause menu (resume, save, load, quit). Already has multiplayer parts: a "lobby" button shown only in a net game, and a separate quit warning for the host |
| `ifs_freeform_load` | Save and load GC games |
| `ifs_freeform_focus`, `_cheat`, `_rise_newload`, `_purchase` | Camera focus, debug cheats, Rise of the Empire hookup, purchase tab container |

## Turn flow

1. `ifs_freeform_main.Enter` loads saved state if there is any. If a battle
   just finished, it calls `ApplyBattleResult(planetNext, winner)` with the
   winner from `ScriptCB_GetLastBattleVictory`, then shows
   `ifs_freeform_result`. Otherwise it reopens whichever screen was saved in
   `curScreen`, or starts the turn.
2. The turn starts with `ifs_freeform_fleet` if the active team is human
   (`ifs_freeform_main.joystick` is set), or `ifs_freeform_ai` if not.
3. On a human turn the player can buy units, buy or equip bonuses, build a
   fleet, and move **one** fleet (`AttemptMove`, undo with `AttemptUndo`).
4. If the move reaches an enemy planet or fleet, `ifs_freeform_battle` opens.
   Otherwise `ifs_freeform_summary` opens.
5. Battle: `ifs_freeform_battle` > `ifs_freeform_battle_mode` (defender picks
   the mode, which calls `SetLaunchMission`) > `ifs_freeform_battle_card`
   (attacker picks a bonus, then defender) > `Next` launches the battle.
6. Launch (`ifs_freeform_battle_card.Next`): `SaveState()` >
   `SaveMissionSetup()` > `ScriptCB_EnterMission()`. The shell Lua
   environment closes here; GC lives on only in the saved state.
7. After the battle a new shell environment opens and step 1 runs again with
   the result.
8. `ifs_freeform_summary` accept > `NextTurn()`: checks victory
   (`ifs_freeform_end`), adds 1 to `turnNumber`, switches team with
   `SetActiveTeam(3 - playerTeam)`, and pushes the fleet or AI screen.

## Where the game state changes

Every change to the galaxy goes through these functions. They are the wrap
points for syncing in Phase 5.

| Change | Function | Called from |
|---|---|---|
| Fleet moves | `ifs_freeform_main:MoveFleet(team, from, to)` | `ifs_freeform_fleet.AttemptMove`, `.AttemptUndo`; `ifs_freeform_ai.UpdateMoveFleet` |
| Fleet built | `ifs_freeform_main:CreateFleet(team, planet)` after `SpendResources` | `ifs_freeform_fleet.BuildFleet`; AI |
| Fleet destroyed | `ifs_freeform_main:DestroyFleet(team, planet)` | `ApplyBattleResult` |
| Credits spent | `ifs_freeform_main:SpendResources(team, cost)` | `ifs_freeform_purchase_unit.Input_Accept`, `ifs_freeform_purchase_tech.Input_Accept`, `BuildFleet`, AI |
| Credits earned | `ifs_freeform_main:AddResources(team, amount)` | `ApplyBattleResult` |
| Units owned | global table `ifs_purchase_unit_owned` | unit purchase screen |
| Bonus cards owned / equipped | globals `ifs_purchase_tech_cards`, `ifs_purchase_tech_using` | tech purchase screen |
| Battle mode chosen | `ifs_freeform_main:SetLaunchMission(mission)` | `ifs_freeform_battle_mode.Input_Accept` |
| Bonus used in battle | `ActivateBonus(team, "team_bonus_<name>")` and `ifs_freeform_main.activeBonus` | `ifs_freeform_battle_card.AcceptBonus`; again in `LoadState` |
| Battle result | `ifs_freeform_main:ApplyBattleResult(planet, winnerTeam)` | `ifs_freeform_main.Enter` |
| Active team | `ifs_freeform_main:SetActiveTeam(team)` | `NextTurn`, battle mode and battle card (to hand the defender the controls) |
| Turn ends | `ifs_freeform_main:NextTurn()` | `ifs_freeform_summary.Input_Accept` (and `.Enter` for the AI) |

## The complete GC state

`ifs_freeform_main:SaveState()` passes the whole campaign to
`ScriptCB_SaveMetagameState` as 26 values, and `LoadState()` reads them back
in the same order. This list is everything that has to match on every
player's machine:

1. `custom` (custom setup options)
2. `scenario` (for example `"rep"`)
3. player name to team table (local profiles)
4. `lastSelected` (last planet selected, per team)
5. `lastFleet` (last fleet used, per team)
6. `planetTeam` (owner of each planet)
7. `planetFleet` (fleet at each planet: team 1, team 2, or 0 for both)
8. `planetNext`
9. `teamResources` (credits per team)
10. `ifs_purchase_unit_owned`
11. `ifs_purchase_tech_cards`
12. `ifs_purchase_tech_using`
13. `playerTeam` (whose turn it is)
14. `turnNumber`
15. `curScreen` (which screen to reopen after loading)
16. `ifs_freeform_fleet.turnNumber`
17. `ifs_freeform_fleet.planetStart`
18. `ifs_freeform_fleet.planetNext`
19. `launchMission`
20. `activeBonus`
21. `winnerTeam`
22. `fleetBattle`
23. `recentPlanets`
24. `planetResources`
25. `battleResources`
26. `soakMode` (automated test mode)

## Findings that affect later phases

- **Two humans already work locally.** The scripts support two local
  controllers on different teams: `teamController`, `controllerTeam`,
  `joystick` (active team's controller) and `joystick_other`. When both teams
  are human, the defender gets the controls for the battle mode and their
  bonus pick. Versus can use this logic, with "controller" meaning "remote
  player". Co-op means both players share one team, so the stock code needs
  no change there; only input from the right player is accepted.
- **The defender acts during the attacker's turn.** In versus, the turn
  passes to the defending team for the battle mode and bonus picks, then
  back. Phase 5 needs a "who may act right now" rule that is separate from
  "whose turn it is".
- **Randomness.** Starting fleets (`ifs_freeform_start_<x>`),
  `SetLaunchMission` (random mode when given a list) and the AI all call
  `math.random`. So only the host runs these, and other players receive the
  result. Players never run their own copy and compare.
- **Battle mission names include the era**, for example `cor1c_con` (Clone
  Wars) and the `g` versions for the Galactic Civil War. A stock mission only
  sets up its own era's two factions. **Cross-era versus (for example
  Republic against Empire) has no stock missions.** It would need custom
  mission scripts. Under the agreed fallback, versus uses each era's default
  rivalry unless that is built.
- **Bonuses are applied in the shell** with `ActivateBonus` just before
  `ScriptCB_EnterMission`. Whether they reach other players in a multiplayer
  battle is the open Phase 6 question.
- **The battle launch saves first.** `SaveState()` runs right before every
  battle and `LoadState()` right after (matching the Phase 2 log). That is
  the natural moment to send the full state to the other players.
- **Pandemic started on online GC.** The pause menu checks
  `ScriptCB_InNetGame` and `ScriptCB_GetAmHost`, and shows a lobby button in
  a net game.
- These are the Steam 2017 scripts. The 1.3 patch replaces some shell
  scripts; compare them in Phase 9.
