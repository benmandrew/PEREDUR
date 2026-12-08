# checkwarnlight-54e1f7d2 — fixed entries

2 weakenable guarantee(s); 0 fixed guarantee(s), 2 fixed assumption(s).

1. (assumption) `G(((control_turn_on) & (!(control_turn_off))) -> X(warnlight_on))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

2. (assumption) `G(((control_turn_off) & (!(control_turn_on))) -> X(warnlight_off))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

