# checkalarm-6bea956e — fixed entries

2 weakenable guarantee(s); 0 fixed guarantee(s), 2 fixed assumption(s).

1. (assumption) `G(((alarm_on) & (!(alarm_off))) -> X(alarm))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

2. (assumption) `G(((alarm_off) & (!(alarm_on))) -> X(!(alarm)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

