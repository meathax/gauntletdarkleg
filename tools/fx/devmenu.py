"""Developer-options driver for effect-reference fixtures (TEST ONLY, never for players).

The game's own developer options display (HudAndOverlayUpdate 0x8007F608, screen 0x8007A7EC) runs only on a
development board: the port's opt-in fixture mode GDL_DEV_BOARD=1 (runtime/native_boot.cpp) leaves the host-debugger
hook word at physical 0x10, as a development system does. The display opens while the cabinet's developer switch is
held: IOASIC SYSTEM bit 0x4000 (switch combination 0 of G_SWITCH_COMBOS 0x80126584), pulled low by the port's
GDL_SOAK_SYSTEM windows. Everything else is player 1's ordinary stick and buttons, so the result is an input replay
plus an environment; nothing writes guest RAM from outside (the game's own debug code changes its state).

Controls while the display is up (player 1; the player does not move meanwhile):
  down / up      next / previous page (pages 4 and 8 are skipped; 33 pages, wrapping)
  right / left   change the page's value (+ / -)
  fight          apply the page (held: auto-repeat, 30 then 20, 10, 6, 3 fields)
  magic          the "-" apply of pages 7, 30, 31
Pages used by the fx fixtures (G_HUD_PAGE 0x8021D030):
  1 TELEPORT nn (value = transmitter; op ["cursor", n, valid]; fight teleports every playing player there), 5 OPEN gates/chests (value toggles), 6 KILL enemies/generators,
  7 ADJUST(+/-) HEALTH SCORE EXP MONEY KEY MAGIC POWER (value 0..6; fight = +, magic = -; money/score steps grow
    1 -> 10 -> 100 -> 1000 with the amount), 9 INVULNERABLE, 11 UNLIMITED (N/A, KEY, MAGIC, KEY&MAGIC),
  27 STARTING WAVE (value = level; fight = go there), 28 STAGE (value ADVANCE/REVERSE/RELOAD/SECRET1; fight with
    ADVANCE ends the level the normal way: tally, shop, next level).
The page and the page values persist across openings; the driver tracks them from the game's start values
(page 0, every value 0) and assumes each spec starts from a fresh boot.

Shop (between levels, game state 0x4011): player 1 down/up moves the cursor over the affordable items (0 exit, 1 key,
2 reflect shot, 3 potion, 4 growth, 5-8 stats, 9 reflect armour, 10 phoenix, 11 rapid fire, 12 3-way, 13 hammer,
14 lightning shield, 15 fire shield, 16 gold invulnerability, 17 full items; ShopPlayerUpdate 0x80088848), fight buys.

Spec (JSON) -> plan (fxrun perform / capture):
  {"name": "shot/ice_3way_devboard", "record": "rec1_war_ice", "cut": 50.0,
   "devmenu": [{"at": 51.0, "ops": [["page", 7], ["value", 3], ["apply", 12.0], ["page", 28], ["apply", 0.12]]}],
   "shop": [{"at": 70.0, "buy": [12], "gap": 0.6}],
   "steps": [ ...ordinary fxrun steps; "after": S instead of "at" = S seconds after the last display window... ],
   "windows_after": [[a, b]]   (trace windows relative to the same point)
   "windows": [[a, b]]}
  python -I tools/fx/devmenu.py SPEC.json [--out PLAN.json]      (default: tests/fx_replays/<name>.json)
The plan carries "env": {"GDL_DEV_BOARD": "1", "GDL_SOAK_SYSTEM": "..."} and "dev_board": true. fxrun perform/capture
pass plan["env"] to the run; the identity check against the production record is reported as not applicable.
An executable built with GDL_DEV_BOARD support is required (--exe); ready/ builds made before it ignore the variable.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPLAYS = HERE.parents[1] / "tests" / "fx_replays"
TAP, GAP = 0.15, 0.35          # one press: about 4 game frames held, then released (one edge each; faster taps lose edges)


def page_next(p):
    m = p + 1
    if m in (4, 8):
        m = p + 2
    return 0 if m >= 33 else m


def page_prev(p):
    m = p - 1
    if m in (4, 8):
        m = p - 2
    return 32 if m < 0 else m


class Menu:
    def __init__(self, player=1):
        self.page, self.player, self.steps, self.cursor = 0, player, [], 1

    def tap(self, t, buttons, hold=TAP, gap=GAP):
        self.steps.append({"at": round(t, 4), "player": self.player, "buttons": buttons, "hold": hold})
        return t + hold + gap

    def run(self, t, ops):
        for op in ops:
            kind = op[0]
            if kind == "page":
                want = int(op[1])
                fwd, p = 0, self.page
                while p != want and fwd < 40:
                    p, fwd = page_next(p), fwd + 1
                back, p = 0, self.page
                while p != want and back < 40:
                    p, back = page_prev(p), back + 1
                if fwd >= 40 and back >= 40:
                    raise SystemExit(f"page {want} not reachable")
                for _ in range(fwd if fwd <= back else back):
                    t = self.tap(t, "down" if fwd <= back else "up")
                self.page = want
            elif kind == "value":            # +n right presses, -n left presses
                n = int(op[1])
                for _ in range(abs(n)):
                    t = self.tap(t, "right" if n > 0 else "left")
            elif kind == "cursor":           # ["cursor", TARGET, VALID]: the transmitter cursor of pages 1/3 to record TARGET;
                # VALID = the ordered record indices the cursor visits (used records whose id is the locator id, below
                # the transmitter count; read them from a dump: 28-byte records at 0x80229480, count 0x8021CEF0)
                valid, want = [int(v) for v in op[2]], int(op[1])
                if want not in valid:
                    raise SystemExit(f"transmitter {want} is not visited by the cursor")
                at = valid.index(self.cursor if self.cursor in valid else valid[0])
                fwd = (valid.index(want) - at) % len(valid)
                back = (at - valid.index(want)) % len(valid)
                for _ in range(fwd if fwd <= back else back):
                    t = self.tap(t, "right" if fwd <= back else "left")
                self.cursor = want
            elif kind == "apply":            # fight for SECONDS (a tap when short)
                t = self.tap(t, "fight", float(op[1]) if len(op) > 1 else TAP) + 0.2
            elif kind == "apply_minus":
                t = self.tap(t, "magic", float(op[1]) if len(op) > 1 else TAP) + 0.2
            elif kind == "wait":
                t += float(op[1])
            else:
                raise SystemExit(f"unknown op {op}")
        return t


def expand(spec: dict) -> dict:
    menu = Menu(int(spec.get("player", 1)))
    windows = []
    for block in spec.get("devmenu", []):
        t0 = float(block["at"])
        menu.cursor = 1                                  # opening the display puts the cursor on the first record from 1
        t1 = menu.run(t0 + 0.5, block["ops"]) + 0.3     # the display opens on the switch edge; half a second to settle
        windows.append((t0, t1))
    for shop in spec.get("shop", []):
        t = float(shop["at"])
        gap = float(shop.get("gap", 0.6))     # the item list scrolls between presses; input is read only while it is still
        cursor = 0
        for item in shop["buy"]:
            while cursor < item:
                t = menu.tap(t, "down", gap=gap)
                cursor += 1
            while cursor > item:
                t = menu.tap(t, "up", gap=gap)
                cursor -= 1
            t = menu.tap(t, "fight", gap=gap) + 0.5
    end = windows[-1][1] if windows else float(spec["cut"])
    extra = []
    for s in spec.get("steps", []):          # "after": seconds after the end of the last developer-display window
        s = dict(s)
        if "after" in s:
            s["at"] = round(end + float(s.pop("after")), 4)
        extra.append(s)
    for w in spec.get("windows_after", []):  # trace windows relative to the same point
        spec.setdefault("windows", []).append([round(end + w[0], 3), round(end + w[1], 3)])
    steps = menu.steps + extra
    steps.sort(key=lambda s: s["at"])
    env = dict(spec.get("env", {}))
    env["GDL_DEV_BOARD"] = "1"
    if windows:
        env["GDL_SOAK_SYSTEM"] = ",".join(f"{a:g}-{b:.3f}:0x4000" for a, b in windows)
    last = max([s["at"] + s.get("hold", 0) for s in steps] + [b for _, b in windows] + [spec["cut"]])
    plan = {k: v for k, v in spec.items() if k not in ("devmenu", "shop", "windows_after")}
    plan.update(steps=steps, env=env, dev_board=True, devmenu_windows=windows)
    plan.setdefault("windows", [[last - 0.5, last + 6.0]])
    plan["notes"] = (spec.get("notes", "") + " DEVBOARD fixture (GDL_DEV_BOARD=1, developer switch SYSTEM 0x4000): "
                     "tools/fx/devmenu.py").strip()
    return plan


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("spec")
    ap.add_argument("--out")
    a = ap.parse_args()
    spec = json.loads(Path(a.spec).read_text(encoding="utf-8"))
    plan = expand(spec)
    out = Path(a.out) if a.out else REPLAYS / f"{plan['name']}.json"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(plan, indent=1) + "\n", encoding="utf-8")
    print(out, len(plan["steps"]), "steps,", plan["env"].get("GDL_SOAK_SYSTEM", "no switch windows"))


if __name__ == "__main__":
    main()
