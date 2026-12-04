import Psp

/-!
Prints `lowerSyn` from `Psp/Syntax.lean` for every PSP pattern, with counts
from 1 to 4, under every scope, over the atoms `p`, `s`, `t`, `z`, `q` and `r`.
Each line is the requirement as `.psp` JSON, with P, S, T, Z, Q and R present
exactly where the pattern and scope read them, a tab, and the formula in SPOT syntax.
`scripts/check_lean_psp_lowering.py` reads it.

    lake env lean --run PspLowering.lean
-/

open Psp

def pats : List Pat :=
  [.absence, .universality, .existence, .precedence, .response] ++
    (List.range 4).flatMap (fun i => [.bresp (i + 1), .binv (i + 1), .bexist (i + 1), .brec (i + 1),
      .mindur (i + 1), .maxdur (i + 1)]) ++
    [.pc21, .pc12, .rc12, .rc21, .cc]

def Psp.Pat.name : Pat → String
  | .absence => "absence"
  | .universality => "universality"
  | .existence => "existence"
  | .precedence => "precedence"
  | .response => "response"
  | .bresp _ => "bounded-response"
  | .binv _ => "bounded-invariance"
  | .bexist _ => "bounded-existence"
  | .brec _ => "bounded-recurrence"
  | .mindur _ => "min-duration"
  | .maxdur _ => "max-duration"
  | .pc21 => "precedence-chain-21"
  | .pc12 => "precedence-chain-12"
  | .rc12 => "response-chain-12"
  | .rc21 => "response-chain-21"
  | .cc => "constrained-chain"

def scopes : List (Scope × String) :=
  [(.globally, "globally"), (.before, "before"), (.after, "after"), (.between, "between"),
   (.afterUntil, "afteruntil")]

def field (used : Bool) (name : String) : String :=
  if used then s!",\"{name}\":\"{name}\"" else ""

def main : IO Unit := do
  for a in pats do
    for (k, kname) in scopes do
      let count := match a.count with
        | some n => s!",\"count\":{n}"
        | none => ""
      let json := s!"\{\"pattern\":\"{a.name}\"{count},\"scope\":\"{kname}\"" ++
        field a.usesP "p" ++ field a.usesS "s" ++ field a.usesT "t" ++ field a.usesZ "z" ++
        field k.usesQ "q" ++ field k.usesR "r" ++ "}"
      let φ := lowerSyn k a (.atom "p") (.atom "s") (.atom "t") (.atom "z") (.atom "q") (.atom "r")
      IO.println (json ++ "\t" ++ φ.render)
