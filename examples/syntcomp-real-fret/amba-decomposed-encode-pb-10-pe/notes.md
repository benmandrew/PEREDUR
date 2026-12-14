Each ASSERT biconditional `hready -> ((X mcode) <-> hgrant_i)` is split into
its two implications, since a FRETISH response is propositional and cannot
hold the X. `hready & X mcode -> hgrant_i` becomes the contrapositive
`continual (hready & !hgrant_i), NextTimepoint !mcode`; `hready & hgrant_i ->
X mcode` becomes `continual (hready & hgrant_i), NextTimepoint mcode`. The
last ASSERT (the !hready hold) splits the same way, one pair per master bit.
