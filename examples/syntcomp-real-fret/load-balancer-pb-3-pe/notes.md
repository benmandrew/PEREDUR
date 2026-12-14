# Fixed entries (FRETISH)

- `G((X(!(grant_0))) | (X(((!(request_0)) & (!(idle))) U ((!(request_0)) & (idle)))))` (assumption) — this assumption is `X G(!grant_0 | ((!request_0 & !idle) U (!request_0 & idle)))`: an obligation that starts at tick 1 (`X G`) and whose body is a strong until `U` nested under the `X`. No FRETISH condition/scope captures the tick-1-onwards until, so it stays fixed.
