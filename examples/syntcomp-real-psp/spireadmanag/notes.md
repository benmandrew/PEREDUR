Translated by the lift class (`lift.json` records A, g0, G1 in the original atom names). A's conjuncts are assumptions, g0's + G1's are guarantees. One guarantee is fixed.

Fixed guarantee (1):
- `G(((do_read_read_control) & (eqz_counter)) -> ((cs_low) U (eq_counter_thirtyfour)))` — a strong until `U`. PSP has no until pattern: response is `F`-based and afteruntil universality gives only the weak `r W s`. Since `r U s == (r W s) & F s`, an exact translation needs two patterns (afteruntil universality q=(do_read & eqz_counter) r=eq_counter_thirtyfour s=cs_low, and a globally response P=(do_read & eqz_counter) S=eq_counter_thirtyfour), i.e. a combination. Kept as one fixed entry.
