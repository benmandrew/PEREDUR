Translated by the lift class (`lift.json` records A, g0, G1 in the original atom names). A's conjuncts are assumptions, g0's + G1's are guarantees. Every guarantee is a weakenable pattern; the fixed entries are assumptions that PSP cannot express.

Fixed assumptions (2):
- `G(((first_selected) & (selected_selected)) <-> (X(first_selected)))` — a next-step biconditional (`X`). PSP has no next-step pattern.
- `G(((second_selected) & (selected_selected)) <-> (X(second_selected)))` — a next-step biconditional (`X`). PSP has no next-step pattern.
