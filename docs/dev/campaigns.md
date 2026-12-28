# Campaigns

The campaign declaration, the verbs that act on it, and what each reading means; `scripts/README.md` is the reference for every flag.

## Campaigns

A campaign is declared once, in `experiments/<name>/campaign.toml`: its branch, its seeds and its phases. The declaration names no host. `enqueue` splits the seeds over the hosts it is given and records the split, so the split exists in one place. Everything that acts on a campaign goes through `scripts/campaign.py`. Never hand-roll an `ssh … nohup … run_experiments.py` line and never choose a seed range at the prompt; two hosts sharing a seed run it twice and the merge keeps one row per key, which costs machine time and yields nothing. `campaign.toml` is tracked (a `.gitignore` negation), because the hosts get it by checking out the campaign's branch.

The verbs are `stage` (put a host on the branch and rebuild it), `enqueue` plus the cron-driven `tick` (the unattended path), `dequeue` (take an entry back out, killing the tick holding it), `reassign` (move a host's unfinished seeds to another host), `status`, `queue` and `collect`.

`campaign.py status` is the source of truth, read-only, and costs about a second. Never carry campaign state in conversation context; re-run the poll later rather than predicting what it will say. Never poll in a loop, and never spawn an agent to watch a run: `enqueue` the campaign and let the five-minute tick drive it.

`KEY_FIELDS` in `merge_experiments.py` and the resume key in `run_experiments.py` are off limits, and `commit`/`dirty` may never join either (see "Commit provenance" in `config-and-provenance.md`): a campaign whose key moved mid-flight re-runs from zero in silence.

## The declaration

A campaign is one directory, `experiments/<name>/`, holding `campaign.toml` and, where it answers a question, the pre-registered `PLAN.md`:

```toml
name = "2026-12-journal"                  # must equal the directory name
branch = "campaign/journal"               # the branch every host runs from
profile = "journal-subject"               # default profile for phases that omit one
build = "cmake --build build-release"     # optional, this is the default
configs = "python3 scripts/arm_configs.py check experiments/2026-12-journal"  # optional, no default
seeds = "0-9"                             # the default for every run phase

[[phases]]
name = "subject"
jobs = 8

[[phases]]
name = "seeded"
profile = "journal-seeded"
seeds = "0-4"                             # this phase alone
jobs = 8
confine = { memory_max = "48G" }          # replaces the host's confine for this phase
```

`configs` runs on the host during `stage`, after the build and before the version check so a failing generator reports as itself, in a subshell so `&&` behaves as written. It has no default, since no line suits every campaign.

A run phase takes `profile`, `jobs`, and optionally `name`, `seeds`, `sweeps`, `specs` and `confine`; the inline `phases = [ … ]` array means the same as `[[phases]]` headers. Each run phase runs the seeds it states, or the top-level `seeds` when it states none. Seed ranges are inclusive and may be comma-separated (`"0-9,20-29"`). Phases run in order and stop at the first failure, so a phase depending on an earlier one is safe. `kind` is `run` (the default), `aurus`, `fingerprint`, `pool`, `reduce` or `analysis`; all but `run` take their own keys and refuse the others by name. Run and aurus phases are split by seed; the other five are not.

A phase states its own seeds because `run_experiments.py --seeds` replaces a profile's seed list rather than intersecting it, so paths with different sample sizes cannot share one range without silently changing the row count.

A declaration names a profile `run_experiments.py` defines and never redefines one, since archived campaigns vendor that file. The load fails on an unknown profile, a `name` that disagrees with its directory, a malformed range, an unknown key, a run phase with no seeds, and a run phase that names a host.

### The hosts file

The lab hosts on offer change from week to week, so they come from a file on the machine that drives the campaign, not from the code or the declaration. The file is `$PEREDUR_HOSTS_FILE`, or `~/.config/peredur/hosts.toml` when the variable is unset; `scripts/hosts.example.toml` is a copy to start from. It holds one table per host:

```toml
[av2]
ssh = "av2"                                      # optional, defaults to the table name
root = "/home/benandrew/projects/counter"        # the PEREDUR checkout on the host
confine = { cpus = "0-15", memory_max = "24G" }  # optional

[av3]
root = "/home/benandrew/projects/counter"
```

`aurus`, optional, is the path of the host's AuRUS checkout, absolute or under `~/`, for an aurus phase. `ssh` is the ssh-config alias, never a fully qualified name, which falls through to password auth under BatchMode. `root` must be an absolute path. Every `--host` is checked against the file, `local` (this checkout) is always accepted, and a missing file stops the verb with the path it looked for and an example. `status`, `queue` and `collect` with no `--host` visit every host in the file. Only the driving machine needs the file: `enqueue` freezes each named host's `ssh`, `root` and `confine` into the queue entry, and the tick reads them from there.

Fingerprint, pool and reduce phases are not split by seed, so they keep their host keys (`hosts`, `host`, `sources`, and a `{host}` in a path), checked against the hosts file.

### Declared arms

A campaign can declare its arms as data, in `experiments/<name>/arms.toml`, so that what each arm ran is a tracked file a reader can check. The file holds a sweep letter, a `[shared]` table and one `[arms.<name>]` table per arm, each key a quoted TOML path such as `"genetic.novelty" = true`. `scripts/arm_configs.py write` merges each arm over `[shared]` and over `example-config.toml`, which holds every key the binary reads at its default, and writes the result to `configs/<scheme>/wkoff/log/sweep_<S>_<arm>.toml` beside the declaration. Every key is written, so a default that moves after the campaign changes none of its configs. `arms.toml` and `configs/` are both tracked (a `.gitignore` negation), and the campaign's profiles in `run_experiments.py` name that `configs/` as their `configs_dir` and their arms as `levels`, with no key of their own.

The declaration refuses an unknown key, a value of the wrong type, a nested table and `runtime.parallel`, which the runner sets. The campaign's `configs` line is `python3 scripts/arm_configs.py check experiments/<name>`, which `stage` and each tick run before any phase. It exits 1 when `configs/` differs from what `write` would produce: a hand edit, a missing or undeclared file, or a default in `example-config.toml` that moved since the configs were written. With `--final` it also refuses a registry that still has `candidate` entries, a `journal-*` profile with no specification or with an entry in its `requires`, and a measure of campaign.toml's `[measures]` table with no producing phase, so the final campaign cannot stage on a partial subject list or with a measure nothing computes. `--campaign <dir>` reads the measures of another campaign's campaign.toml, such as the pilot's, which runs the journal campaign's arms.

A phase that runs no profile, such as an `aurus` phase, reads its subjects from a list file. The declaration can state such a list as a `[lists."<file>.txt"]` table with a registry `role` and a list of `languages`. `write` then puts the input paths of the matching registry entries, one per line and in registry order, in `lists/<file>.txt` beside the declaration, and `check` compares that file with the registry like a config, so a role that moved since the list was written stops the stage. With `--final`, `check` also refuses an empty list.

A `[designs."<file>.toml"]` table declares the pooled design of one profile's runs, the input of `scripts/pooled_design.py`. It takes a `profile`, the `seeds` to pool, the `rebuilds` directory under which a host analysis phase writes `climb_free.py`'s rebuilds, and optionally an `aurus_out` and `aurus_list` naming an aurus phase's output and subject list. `write` puts the design in `designs/<file>.toml` and its subjects, one per line, in `designs/<file>-subjects.txt`. Each design pools every arm of the profile, the climb-free reading of each arm that climbs (its `-preclimb` arm), and on the TLSF subjects that AuRUS ran, the arm `aurus`. Its contrasts are the pre-registered ones of `arm_configs.design_contrasts`. `check` compares both files with the declaration like a config.

`arm_configs.py verify experiments/<name> --results <tree>...` holds the runs to the declaration. A run's `config.toml`, less the `parallel` line the runner adds, must equal one declared config byte for byte, and its `run.json` must record every declared key at the declared value. A recorded null passes only where the arm leaves that key at its default, since the binary writes null for a key its repair path does not read. It also refuses a `stopped_by` other than the declaration's `stopped_by_expected` (default `individuals`), a dirty build and runs from more than one commit, and it lists the runs that have no `run.json`, which failed or were killed before they could write one, and those killed at the cap with a stats-only `run.json` (`stopped_by` `killed`, "Killed runs" in `docs/dev/algorithm.md`), whose config and commit it checks but not their `stopped_by`. Run it on the pilot before the final campaign is enqueued, and on each collected tree before analysis.

`--max-failed F` also refuses trees where more than the share `F` of the ended runs are a `crash` or a `tooling-error` in `harness.json`. `run_experiments.py` exits 0 when runs crash, so a run phase alone does not stop the queue. An analysis phase of scope `host` that runs `verify --max-failed` after a run phase does: phases run in declaration order, and an entry whose phase has failed its three attempts stops there.

An `[accepted_commits."<full 40-digit hash>"]` table in `arms.toml` lets a campaign hold runs from more than one engine commit, for a bug fixed part-way through. Each table needs a `reason`, and can limit the commit to some `arms` or `languages`. With any such table present, `verify` requires every run's commit to be listed and to cover the run's arm and language, so it also finds a stale run that a rerun should have replaced. The checkout's own commit, the one `verify` runs from, counts as declared for every arm and language unless a table names it, because a commit cannot state its own hash and an entry pinned to it builds the engine from it. With no table, all runs must share one commit.

### Confining a host

A host shared with other users' jobs carries `confine = { cpus = "0-15", memory_max = "24G" }` in its table of the hosts file, and every run, fingerprint, pool and reduce phase on that host is confined by it. A phase may carry a flat `confine` table of its own, which replaces the host's on whichever host runs the phase; `confine = {}` runs it unconfined. `cpus` is a `taskset -c` list without strides, and `memory_max` a systemd size, a whole number with an optional `K`, `M`, `G`, `T`, `P` or `E` suffix or a percentage from 1% to 100%. The load refuses anything else and an unknown key.

`enqueue` freezes the host's confine into the entry, so editing the hosts file does not move a queued campaign.

With either key set for the host, the tick launches the runner as `systemd-run --user --scope -q --collect --unit peredur-<entry stem>-p<phase index> -p MemoryMax=<memory_max> -p MemorySwapMax=0 taskset -c <cpus> <runner command>`, keeping only the parts whose key is set; with neither, the command is unchanged. The scope holds the runner and every engine process under it, and refuses swap. The unit name is one per queue entry and phase, so it is stable across attempts, and `--collect` unloads a scope the OOM killer failed, which would otherwise block the next attempt's scope of the same name. Cron sets neither `XDG_RUNTIME_DIR` nor `DBUS_SESSION_BUS_ADDRESS`, without which `systemd-run --user` cannot reach the user manager, so the tick supplies `XDG_RUNTIME_DIR=/run/user/<uid>` when both are unset. The queue log's `started` line records the wrapper.

The CPU set goes through `taskset` because `-p AllowedCPUs=` does nothing on these hosts: their user systemd managers delegate the cpu, memory and pids controllers but not cpuset, so the property is accepted, ignored in silence, and the runner still sees CPUs 0-31. `os.cpu_count()` also reports the whole host inside the set, so `run_experiments.py` sizes each run's thread pool from `os.sched_getaffinity(0)`, and `peredur` reads its own affinity.

`systemd-run --scope` and `taskset` both exec their command in place, so the runner keeps the tick as its parent and its own `comm` and arguments. `dequeue`'s process tree and `status`'s profile match therefore work through the wrapper unchanged; `test_campaign.py` checks both against stub wrappers.

## Staging a host

```sh
python scripts/campaign.py stage 2026-12-journal --host av2 --host av3 --dry-run   # probe only
python scripts/campaign.py stage 2026-12-journal --host av2 --host av3
```

`stage` needs at least one `--host`.

`stage` pushes the branch, then on each host fetches it, checks out the pushed commit, builds, runs `configs`, checks the configs directory of every phase's profile, and confirms `build-release/peredur --version` names that commit with `dirty=0`. A failing host is reported and nothing launches. The configs check runs even with no `configs` key, because `run_experiments.py` exits 1 on a directory holding no `.toml` and a queued campaign would spend its attempts discovering that one tick at a time.

Staging *refuses by default* the three ways to destroy work that cannot be recovered from this side: a dirty checkout, a live `peredur` or `run_experiments.py`, and a checkout on another branch. All three are reported at once. Hosts normally sit on somebody's in-flight branch, so `--force` is the expected answer, and it must be a deliberate one: it prints the modified files, branch and head, then requires the host name typed back at a terminal, and refuses outright without one, so no script can reset a machine.

`git clean` is never run, since a host's untracked files are its results; `checkout -f` discards tracked modifications alone. An unforced stage also refuses a checkout ahead of the pushed commit rather than dropping those commits. That check needs the fetch, so it runs on the host rather than in the probe, which is why `--force` asks for confirmation whenever it is passed; gating the prompt on the probe made the flag inert for exactly that host. Rebasing a campaign's branch puts every staged machine in that state at once.

## Launching

**`enqueue`** hands the campaign to the host's queue and returns. It is the only way to launch: the tick starts it within five minutes and `queue` says where it got to. A second entry for the same campaign needs `--again`, since two entries mean two runners resuming off one CSV.

```sh
python scripts/campaign.py enqueue 2026-12-journal --host av2 --host av3
python scripts/campaign.py enqueue 2026-12-journal --host av2 --host av3 --split av2=0-9,av3=10-29
```

`enqueue` splits the seeds of every run and aurus phase into contiguous, near-equal blocks, one per host in the order the hosts are given, the first hosts taking any remainder. `--split` states the blocks instead, as `HOST=RANGE` parts separated by commas; a part with no `=` continues the host before it (`av2=0-4,20-24`). The split is one map from seed to host over every phase, so every phase runs a seed on the same host. A split that gives a seed to two hosts, leaves one out, names a seed no phase declares, names other hosts than `--host`, or leaves a host with no seed is refused. So is a split that leaves a host with no seed of a run or aurus phase that a `host` analysis phase reads, through its `after` and the phases those name: that phase would run on missing inputs there, and an empty output could not be told from a lost one. The refusal offers an interleaved `--split` (`av2=0,2,4,6,8,av3=1,3,5,7,9`), which the journal campaign needs, since its seeded and AuRUS phases run fewer seeds than the subject phase. The split is by seed only; a host's share of a phase is the phase's seeds that fall in its block.

`enqueue` prints the split, freezes each host's share into its entry as `phase_seeds`, and appends it to `experiments/<name>/assignment.toml` with the commit and the entry each host was given. Commit that file beside `campaign.toml`: `reassign` reads it when a host cannot be reached, and `collect` reads the moves recorded in it. No verb takes a seed range from the prompt except through `--split`, and editing the declaration mid-flight cannot move seeds under written rows, since the entry froze them.

## Moving seeds to another host

```sh
python scripts/campaign.py reassign 2026-12-journal --from av2 --to av3 --dry-run
python scripts/campaign.py reassign 2026-12-journal --from av2 --to av3
```

`reassign` moves the seeds one host has not finished into a new entry on another host. When the old host answers, its live entries for the campaign are cancelled first, so it writes no more rows, and then each seed of the phase it was on is checked: a run phase by the runner's own `--dry-run` plan for that seed, an aurus phase by counting the seed's rows in its CSV against its subject list. Seeds of phases it had passed are finished; seeds of later phases are not. A seed unfinished in any phase moves with every seeded phase the host holds it in, finished ones included, so the AuRUS and PEREDUR runs of one seed stay on one host and their wall times still pair. When the old host cannot be reached, nothing it finished can be read, so `reassign` moves every seed of its recorded share (from `assignment.toml`) and says so; its entry is left alone, and should be dequeued if the host comes back.

The new entry runs at the old entry's commit and records `reassigned_from`, the old entries and whether the progress was read. It skips fingerprint, pool, reduce and cross analysis phases, which are not split by seed, and runs host analysis phases over the trees the new host writes. The move is appended to `assignment.toml` with the results CSV or output tree of each phase it touched; commit it.

`collect` reads every recorded move. For a results CSV it drops the old host's rows of the moved seeds from what that host sent, replaces local rows of the same keys with the new host's, and prints both counts; for an aurus phase's `--outputs` tree it drops the old host's rows of the moved seeds from its `aurus_results.csv`. A row the old host wrote before the move therefore never reaches the merge, even where the new host has not yet rerun that seed.

## Fingerprint phases

A `fingerprint` phase fingerprints the pooled repairs of each subject, for the pooled diversity measure. It runs `scripts/fingerprint_members.py`, which, per subject in the host's subject list: writes each pooled node from `<members>/<subject>.jsonl.gz` to a file, draws `words` lasso words with black over the members (a node once per member that holds it) through `build-release/fpdraw ltl` and `scripts/draw_black.py`, and evaluates every node on the words with `fpdraw eval` into `<out>/<subject>/fp.tsv`. It is not seed-split. `{host}` in a path becomes the host's name, a path may be absolute or relative to the checkout, and `hosts`, when present, is an array of host names that narrows the hosts the phase runs on. The phase takes no `profile`, `sweeps` or `specs`.

```toml
[[phases]]
name = "fingerprint"
kind = "fingerprint"
subjects = "experiments/x/subjects-{host}.txt"   # one subject per line, committed
members = "experiments/x/members"               # <subject>.jsonl.gz, committed
work = "experiments/x-work"                     # node files and LTL dumps
out = "experiments/x-out/fp"                    # words, .meta, fp.tsv: what collect copies
words = 32768            # defaults: 32768, 3, 8, 30
seed = 3
workers = 8              # parallel black draws
black_timeout = 30       # seconds per draw
```

`fpdraw` is `EXCLUDE_FROM_ALL`, so the campaign's `build` names it: `sh -c 'cmake --build build-release && cmake --build build-release --target fpdraw'`. A subject whose draw gets any black `ERROR`, or no word at all, fails the pass and leaves no words behind. Each step's output is written whole and renamed into place, and a subject is done once its `fp.tsv` exists, so a killed pass resumes at the first missing step of the first unfinished subject. The pass exits 0 only when every subject is done. The tick refuses the phase by name where the subject list or members directory is missing, and `status` shows it as `fingerprint:<campaign>.<phase>` with finished subjects against the subject count.

A design (read by `scripts/pooled_design.py`) names, per subject, the results directory and run-directory pattern of each arm, its seeds, and the contrasts between arms. A group's `results`, `run_dir`, `seeds` and `members` apply to every arm, except where its `sources` table gives an arm its own, so one subject can pool arms from two result trees or with different seed counts. `pool_members.py` and `pooled_reduce.py` read it.

A `pool` phase runs `scripts/pool_members.py` on the host, for subjects whose runs are all on that host:

```toml
[[phases]]
kind = "pool"
design = "experiments/x/design.toml"
subjects = "experiments/x/subjects-{host}.txt"
copy_from = "experiments/x/members"   # optional: the committed pool
out = "experiments/x-members"          # under an ignored path
```

For each subject in the host's list, a subject whose `<copy_from>/<subject>.jsonl.gz` exists is copied byte for byte, with its `index.csv` rows carried over, after its checksum and arms are checked against that index. Every other subject is pooled from the host's results directories. The phase never passes `--allow-missing`, so a run directory that is missing or has no `run.json` fails the subject and the pass. `out` must differ from `copy_from`, which keeps the committed pool unchanged, and belongs under an ignored path so the checkout stays clean. Progress is one row per subject in `<out>/done-<subjects stem>.csv`, and `status` shows it as `pool:<campaign>.<phase>`. The tick refuses the phase by name where the design, the subject list or `copy_from` is missing. Its `{host}` and `hosts` rules are the fingerprint phase's. A fingerprint phase after it names `out` as its `members`.

A pooled pass has local steps around its phases. Before them, `scripts/pool_members.py DESIGN OUT` pools each subject's members (the files named in each run's `accumulated/maximal.tsv`, or its `repair_N.json`) over every arm and seed. Identical sorted JSON is one node. The output is committed as the phase's `members`. Pooling is local because each host holds only its own seeds of a results directory: run it after `collect` has brought every host's runs home. It refuses a subject with a missing or unfinished (no finished `run.json`, and not capped) run directory unless given `--allow-missing`. Where every run of a subject is on one host, a `pool` phase does this step on the host instead. After the fingerprint phase, `collect --outputs` brings back the fingerprints, and `scripts/pooled_reduce.py DESIGN MEMBERS COLLECTED OUT` (or a `reduce` phase on a host, below) writes ball-radii containment tables per contrast, with an exact signed-rank test per contrast and a Holm correction within each contrast family.

`collect --outputs <out>` copies each host's `experiments/<out>/` into `experiments/<out>/<host>/` and joins nothing; it is the collect for a fingerprint phase, whose output is a tree. A host with no files is INCOMPLETE.

## AuRUS phases

An `aurus` phase runs AuRUS, the comparison baseline, over a committed list of TLSF subjects, through `scripts/aurus_campaign.py`:

```toml
[[phases]]
kind = "aurus"
name = "baseline"                              # default: aurus
subjects = "experiments/x/aurus-subjects.txt"  # committed, one TLSF path per line
out = "experiments/x-aurus"                    # each host's runs, CSV and manifest
seeds = "0-9"                                  # repeat indices; or the top-level seeds
only_inputs_a = false                          # required: pass -onlyInputsA or not
gato = 7200                                    # AuRUS's GA timeout, seconds (default)
jobs = 10                                      # AuRUS runs at once (default)
aurus_commit = "e1cfadf"                       # optional: the commit the checkout must report
spot_bin = "build-release/third_party/spot/bin"  # optional: put first on PATH for AuRUS
```

AuRUS takes no seed, so a seed is a repeat index. It names the run and splits the work, and `enqueue --host` splits it like a run phase's seed. `only_inputs_a` has no default because the AuRUS authors' own drivers disagree on `-onlyInputsA`, and without it AuRUS may assume over its own outputs. The other flags are fixed in the script, with the reason for each.

The AuRUS checkout is the host's `aurus` key in the hosts file, which `enqueue` freezes into the entry, or else `$PEREDUR_AURUS_ROOT` in the host's environment. Its version is the first word of its `COMMIT.txt`, or else its git head. The script refuses to start when it cannot find the checkout or its version, and when `aurus_commit` is set and the checkout reports another.

AuRUS edits only ASSUME and GUARANTEE sections, so a subject from a seeded corpus may need its `ASSERT φ` moved to `GUARANTEE G (φ)` and its `REQUIRE ψ` to `ASSUME G (ψ)`. The script runs that rewrite (`aurus.tlsf` beside the subject) only where `scripts/aurus_rewrite.py` recorded it as exact in the corpus's `aurus.tsv`. Every other subject runs as written, and its row says why: `unchanged` (nothing to move), `differs`, `timeout`, `error` or `unchecked` (no row in `aurus.tsv`). A subject is named by its directory when the file is `spec.tlsf`, and by its stem otherwise.

Each run keeps AuRUS's whole output in `<out>/<subject>/seed-NN/`, and a row of `<out>/aurus_results.csv` follows it: the subject, the seed, the AuRUS commit, the rewrite, the input it ran, the outcome (`repaired`, `none`, `killed`, `failed` or `no-output`), the solution count, AuRUS's own and the external wall time, the exit code, the peak resident set, the output directory and AuRUS's settings string. A run that outlives `gato` by 300 s is killed with its process group. The phase resumes by (subject, seed): a pair with a row is skipped, and a directory with no row is kept as `seed-NN.partial-K` and the pair runs again. The per-host manifest `<out>/aurus-manifest-<hostname>.json` records the AuRUS path and commit, the flags, each subject's rewrite, the seeds and the counts.

`status` shows the phase as `aurus:<campaign>.<phase>`, with rows against the runs planned, from a copy of the manifest under `experiments/compare-manifests/`. The tick refuses the phase by name when the subject list is missing. `collect --outputs <out>` brings each host's tree home, and drops from the old host's copy of the CSV the rows of any seed `reassign` moved away from it. `reassign` reads an aurus seed as finished when every subject in the list has its row.

## Reduce phases

A `reduce` phase runs the reductions of a pooled pass on one lab host, after the fingerprint phases, so they need neither a hand-typed ssh line nor the laptop's memory:

```toml
[[phases]]
name = "reduce"                                  # optional, this is the default
kind = "reduce"
host = "av2"                                     # the one host that gathers and reduces
design = "experiments/x/design.toml"
members = "experiments/x/members"                # every subject's pool, not one host's
outputs = "experiments/x-out"                    # the output set, at this path on every source
collected = "experiments/x-collected"            # <host>/ copies land here
out = "experiments/x-reduced"                    # what `collect --outputs x-reduced --host av2` brings home
sources = ["av2", "av3"]                         # optional: every campaign host
jobs = 4                                         # pooled_reduce.py --jobs, default 1
pooled_balls = true                              # --pooled-balls; also pooled_only, no_balls, strength
ball_k = [1, 3, 5]                               # optional --ball-k
pooled_draws = 20                                # optional --pooled-draws
```

The phase runs on `host` alone; every other host's entry skips it. Paths are relative to the checkout, and `{host}` becomes `host`. `outputs`, `collected` and `out` must be three separate trees, and `out` must lie under `experiments/`. The load refuses an unknown key, a missing path, a `host` or source the campaign lacks, `pooled_balls` with `pooled_only`, and more `jobs` than the CPUs `confine` gives the host.

On its tick, the host first reads each other source's queue over ssh. It waits, spending no attempt, until that host's newest entry for the campaign at the same commit has passed every phase before the reduce; `last_error` says `waiting: ...`, the log gains a line only when the reason changes, and later entries on this host wait behind it, since the queue runs in strict order. A source whose queue cannot be read spends an attempt, so a broken route between hosts fails by name rather than waiting in silence. It then gathers: `rsync -a --delete` of each source's `outputs/` into `collected/<source>/`, the host's own by a local copy and the others' over ssh from `source_root`, the route `collect --outputs` pulls along. The gather goes host to host because the tick runs unattended under cron, where a relay through the laptop would need somebody at it. It needs batch-mode ssh from the reduce host to each source: on 2026-11-20, av2 reached av3 without an agent, but av3 refused av2 with "Host key verification failed", so name `host = "av2"` until av3 knows av2's host key. A source that yields no files fails the attempt.

Then `pooled_reduce.py DESIGN MEMBERS COLLECTED OUT` runs, with the phase's options. The gather and the reduction run under the phase's `confine`, in scopes named after the entry's unit (`-gather`, `-reduce`). Each finished step is a row of `<out>/done.csv` with a digest of its inputs (the gathered trees, the design and the members, by path, size and mtime) and its command. A step whose row matches is skipped, so a rerun after a failure resumes at the first unfinished step, a rerun over unchanged inputs repeats nothing, and new output on any source reruns the reduction. The tick refuses the phase by name where the design, the members or this host's own `outputs` is missing. `status` shows it as `reduce:<campaign>.<phase>`, with steps done against steps planned from its manifest under `experiments/compare-manifests/`; a live reduction is matched by its output directory and the gather by its destination, and staleness is read off the entry's log, which the reduction prints to. `tick --dry-run` prints the wait, the gathers and the reduction without running any.

`collected` and `out` are untracked under `/experiments/*/*`, like any large output.

## Analysis phases

An `analysis` phase runs one script of the checkout with declared arguments, so each step from the runs to the paper's tables is part of the declaration:

```toml
[[phases]]
kind = "analysis"
name = "aurus-maximal-subject"             # required, unique
scope = "host"                             # host, cross or spread
script = "scripts/aurus_maximal.py"        # a scripts/*.py file of the checkout
args = ["experiments/journal-aurus-subject", "--jobs", "8"]
after = ["aurus-subject"]                  # earlier phases it reads; may be empty
path = ["build-release/third_party/spot-2.16.3/bin"]   # optional: first on PATH

[[phases]]
kind = "analysis"
name = "reduce-runs"
scope = "cross"
script = "scripts/journal_reduce.py"
args = ["--out", "experiments/x-tables", "experiments/results-x",
        "experiments/x-gathered/*/experiments/results-x"]
after = ["aurus-maximal-subject"]
gather = ["experiments/results-x"]         # cross only: trees copied from the other hosts
collected = "experiments/x-gathered"       # cross only: <host>/<path>/ copies land here

[[phases]]
kind = "analysis"
name = "fingerprint-x"
scope = "spread"
script = "scripts/fingerprint_members.py"
args = ["--share", "{share}", "experiments/x/subjects.txt", "experiments/x/members",
        "experiments/x/work", "experiments/x/collected/{host}/fp"]
after = ["reduce-runs"]
push = ["experiments/x/members"]           # spread only: copied to the other hosts first
returns = ["experiments/x/collected/{host}/fp"]  # spread only: copied back from each
```

The command is `python3 <script> <args>`, run in the checkout, under the host's `confine`. In an argument, `{host}` becomes the host's name, and an argument holding `*`, `?` or `[` that does not start with `-` is replaced by the checkout paths it matches, sorted, or by none. A glob over `collected` therefore names every gathered copy of a tree, and names none on a campaign enqueued on one host. An argument starting with `@` is a glob whose matches would crowd the command line, such as every run directory of a tree: the tick writes its sorted matches, one a line, to `experiments/compare-manifests/<campaign>.<phase>.<n>.args` and passes `@<that file>`, which the script's parser reads back as the same arguments. The load refuses an `@` argument to a script whose parser does not set `fromfile_prefix_chars="@"`. `path` names directories relative to the checkout to put first on `PATH`, for a script that finds a tool there. The phase is done when the script exits 0; another exit spends an attempt, and the next attempt runs the script again, so each script skips or rewrites its own finished output.

A `host` phase runs on every host, over that host's own trees: per-run steps such as climb-free rebuilds, scoring, and `journal_rq1.py aurus-runs`, which reads `run.log` birth times that a copy loses. It runs on a reassigned entry too. A `cross` phase runs once, on the first of the campaign's hosts by name (av2 of av2 and av3), whatever order `--host` gave them in; every other entry skips it, as does a reassigned one. Before it runs, that host reads each other host's queue over ssh and waits, spending no attempt, until that host's entry has passed every phase in `after`, as a reduce phase waits. A host with no live entry for the campaign at the entry's commit, such as one whose entry a reassignment cancelled, is never waited on: the phase spends an attempt naming the host and any cancelled entry, and fails once its attempts are spent, since the hosts were enqueued together and that host's trees cannot be gathered. It then copies each `gather` path, a tree or a file such as the harness CSV beside a run tree, from each other host with `rsync -a --delete -R` into `<collected>/<host>/<path>`, from `source_root`; a path the host lacks fails the gather. The analysis host needs batch-mode ssh to the others and they need none to it. A cross phase with no `gather` waits for nothing and copies nothing.

A `spread` phase runs on every host, each over its share of the work, for a script that splits its input by `--share K/N` as `fingerprint_members.py` does. In an argument, `{share}` becomes `K/N`: N is the number of hosts the entry was enqueued with, and K is the host's place among them in sorted order, so the cross host (the first by name) has share 0. On the cross host, the tick first copies each `push` path to the same path under every other host's checkout with `rsync -a --delete -R`, to `source_root`, then writes an empty marker file on that host over ssh, `experiments/queue/spread/<campaign>.<phase>.<commit>`. It then runs its own share. After that it waits, spending no attempt, until each other host's entry has passed this phase, as a cross phase waits, a host with no live entry being an error. Last, it copies each `returns` path from each other host, with `{host}` replaced by that host, to the same path here with `rsync -a -R`, which deletes nothing, so a path without `{host}` merges the hosts' files. The entry records the push (`spread_pushed`) and the finished share (`spread_ran`) by phase index, so a tick that waits or fails after them does not do them again. Every other host waits, spending no attempt, until the marker for the campaign, phase and commit is in its own checkout, then runs its share and is done. So ssh goes only from the cross host to the others. An entry enqueued on one host has share `0/1` and pushes, waits for and returns nothing. A reassigned entry skips a spread phase, as it skips a cross phase; the share of the host it replaced then never runs, and the cross host's wait fails on that host's cancelled entry. A marker stays in place, so a second enqueue at the same commit runs its shares on the others as soon as it reaches the phase, over the members the first push left. `tick --dry-run` prints the wait, the pushes, the markers, the run and the returns without doing any.

`after` must name phases declared earlier, and the load refuses an unknown key or scope, a script outside `scripts/` or missing from the checkout, a placeholder other than `{host}` (and `{share}` on a spread phase), a path with `..`, `gather` on a host or spread phase, `push` or `returns` on a host or cross phase, `{host}` in a `push` path, and a `push` or `returns` path outside `experiments/`. A `[measures]` entry whose `phase` is an analysis phase and that states a `script` must name that phase's script. `close` vendors each analysis phase's script with the others.

## Reading a run

`status` never caches, and progress is never derived from a CSV's length. It prints each host's checkout, one row per campaign, and the queue.

STATE is one of four:

- `done` — the runner's plan reports every row done.
- `running` — a runner names this profile *and* the newest `run.log` is under three hours old.
- `stuck` — the runner is there but the log is older. Three hours is the harness's bound on one run's silence (3600s `peredur` plus 1800s `compare`, doubled for `--jobs 1`), so investigate rather than wait.
- `stalled` — no runner names this profile; a finished-but-incomplete campaign and a rebooted host look the same, so the row keeps its counts.

A run that aborts with `fatal: scoring failed for N of M individuals` still writes a row, with `tooling_error = 1` and `best_relation = tooling-error`. That abort means an external tool such as `ltl2tgba` timed out on most of a generation, which says nothing about the search. Without a row, every resume would run it again and the campaign could never reach `done`. Analyses exclude these rows. Any other non-zero exit, a crash included, writes no row, so the next resume retries it. A CSV whose header has no `tooling_error` column keeps only the `best_relation` marker.

Tables are coloured only on a terminal, since `tick` logs to `$HOME/.peredur-queue.log` and `status` is often piped. `NO_COLOR` and `--no-color` disable colour, `CLICOLOR_FORCE=1` forces it for `less -R`, and `--json` is never coloured.

A `~` before ROWS means the whole CSV was counted because the runner returned no plan, which overstates progress. A `!` after BRANCH means the checkout has left the manifest's branch, so a resume would produce rows from other code. A `*` after BINARY means the launch used `--allow-stale-binary`, so its rows name a commit they did not come from.

## The binary freshness gate

`run_experiments.py` and `stage` both refuse a binary whose commit differs from HEAD, built dirty, or unable to answer `--version`.

`--allow-stale-binary` is legitimate only when rows should carry the older commit: reproducing an archive at its `PROVENANCE.json` revision, or topping up a campaign unaffected by later commits. It never bypasses a failed build or saves a rebuild before a published campaign; the `*` is permanent.

## The queue

Entries live at `experiments/queue/NNN-<name>.toml` on their host, numbered from 001, and are untracked so state rewrites never dirty the checkout.

```
*/5 * * * * cd /home/benandrew/projects/counter && python3 scripts/campaign.py tick --host av2 >> $HOME/.peredur-queue.log 2>&1
```

`campaign.py cron --host av2 --print` only prints that line, since installing it would edit somebody else's crontab from a script.

A host set up before the rename to PEREDUR has a crontab that logs to `$HOME/.counter-queue.log`, and holds its lock at `~/.counter-queue.lock`. Migrate it while no tick is running: replace the crontab line with the one above, move the old log to `~/.peredur-queue.log`, and delete the old lock file. The checkout directory keeps its name, so the `cd` in the line does not change.

A tick takes the lock at `~/.peredur-queue.lock`, recovers any `running` entry, and runs the lowest-numbered queued entry's next phase in the foreground, holding the lock throughout so a hand-typed tick cannot race the cron one into a second runner. Never wrap the tick in `flock` on that lock file: a flock lock attaches to the open file description, so the inherited descriptor denies `acquire_lock`, both exit 0, and until 2026-08-13 no phase ever ran.

| From | To | On |
| --- | --- | --- |
| — | `queued` | `enqueue` |
| `queued` | `running` | a tick picks the lowest-numbered entry |
| `running` | `queued` | the phase finished and another remains |
| `running` | `done` | the last phase finished |
| `running` | `queued` | the phase failed or the tick was interrupted, attempts left |
| `running` | `failed` | the same, with the attempt cap reached |
| `failed` | `queued` | `campaign.py requeue --host av2 001-name.toml` |
| `queued` | `cancelled` | `campaign.py dequeue --host av2 001-name.toml` |
| `running` | `cancelled` | the same, having killed the tick holding it |
| `cancelled` | `queued` | `campaign.py requeue --host av2 001-name.toml` |

`dequeue` stops a campaign by setting `cancelled`. For a running entry it lists the child processes, kills the tick, then kills the runner and `peredur`. The tick dies first because it would otherwise overwrite the cancellation from its in-memory copy at phase end; the children are listed first because they reparent to init once it dies, and killed after because the runner outlives its tick. Entries are tombstoned so their numbers are never reused, `requeue` puts one back, and `--dry-run` only names the processes it would kill. Never edit queue TOML by hand.

`running` without a lock holder means an interrupted tick. Recovery costs one attempt and resumes from the CSV. After the attempt cap (three by default, `--max-attempts`), the entry stops with `last_error` until `requeue`, after `experiments/queue/NNN-<name>.log` has been read.

## A tick stages its own branch

With nobody at a terminal to confirm `--force`, a tick on the wrong branch stages itself: it fetches the entry's commit, checks it out, builds, and reads `build-release/peredur --version` before the phase. A tick whose checkout is already at the entry's commit still builds and reads the binary back, because a staging that checked out and then failed its build leaves HEAD there over the previous commit's binaries. `--no-stage` skips that build too.

It stages for the branch alone and still refuses, spending an attempt with the reason in `last_error`:

- **A dirty checkout.** Uncommitted edits cannot be fetched back.
- **A live `peredur` or `run_experiments.py`.** A checkout would rebuild the binary its remaining rows name.
- **A HEAD no remote branch contains.** An unpushed commit cannot be reconstructed.

When staging moves `scripts/`, the tick re-execs once, since the old `campaign.py` would misread a newer declaration as a bad one. It passes the queue lock descriptor to the new process, spends no attempt, and sets `PEREDUR_TICK_RESTARTED` to prevent loops. The check diffs the two commits under `scripts/`, so a branch on the same scripts runs in the tick that staged it. A tick reads no declaration before it stages, so a host whose current branch predates a phase kind still runs it, provided that branch has the restart (`f0e4723`, 2026-09-08).

`stage --force` is the only way past the refusals. `tick --no-stage` restores manual staging for a host driven by hand.

`enqueue` pushes the branch and freezes its commit and build command into the entry, because a tick cannot read `campaign.toml` before checkout. It also freezes each named host's address and the host's confine, so a lab host needs no hosts file: the tick checks no host name and reads the rest from the entry. Freezing also keeps every phase on one binary. A branch moving after `enqueue` does not move the entry; re-enqueue to use a new commit.

Entries run in strict numerical order, and a campaign keeps its number between phases until done. `campaign.py queue` shows each entry's branch and commit.

A tick checks its phase's configs first and runs `configs` only when something is missing; with no command declared it fails by name.

An entry with no frozen commit refuses; run `stage` by hand.

## Collecting and closing

```sh
python scripts/campaign.py collect --profile journal-subject --dry-run
python scripts/campaign.py collect --profile journal-subject
```

`collect` rsyncs each host's results and merges on the natural key through `merge_experiments.py`, verifying a union rather than a sum: disjoint ranges overlap on nothing, a re-collect on everything, and only the union separates either from a silent loss. A host that answers with nothing prints INCOMPLETE, since arithmetic over the hosts that answered agrees with itself. For a profile absent from `run_experiments.PROFILES` (an unmerged branch, or a retired campaign), give `--csv` and `--results-dir`; `collect` refuses to guess.

Closing a campaign means the archive can be read without the git history. `scripts/archive_campaign.py close` does the mechanical part, and refuses rather than guesses where the outputs disagree:

```sh
python3 scripts/archive_campaign.py close experiments/<campaign> \
    --collected experiments/results-x.csv --collected experiments/results-x \
    --plan experiments/results-x-plan-av2.csv --plan experiments/results-x-plan-av3.csv
python3 scripts/archive_campaign.py close --check experiments/<campaign>
```

`close` reads the binary commit from the results CSVs' `commit` and `dirty` columns, every `run.json` and every launch manifest it is given. It refuses when they name more than one commit, a dirty build or a commit this repository lacks; `--allow-mixed-commits` records them all, lists them, and vendors from the commit with the most rows. It then checks that `main` or a `provenance/*` tag holds every recorded commit, including each launch manifest's `git.head`. Where neither does, it prints the `git tag -a provenance/<name> <sha> -m ...` and `git push` lines and writes nothing; cut and push the tag, then run `close` again. It never creates or pushes a tag itself.

With those checks passed, `close` vendors `arm_configs.py`, `run_experiments.py`, `merge_experiments.py`, `campaign.py`, the script each phase kind launches (`fingerprint_members.py` with `draw_black.py` and `fpdraw.cpp`, `pool_members.py`, `pooled_reduce.py`, `aurus_campaign.py` with `aurus_rewrite.py`, and each analysis phase's declared script, with `gr1_vacuity.cpp` for `gr1_screen.py`) and every `scripts/` module those import, all at that commit, into `experiments/<campaign>/scripts/`. It checks each copy with `git hash-object` against the commit's blob. It writes `PROVENANCE.json` with `status: closed` and `attribution: recorded`, the run window in UTC, each results CSV's rows, keys and per-arm, per-spec seed coverage, the binary and profile commits, the `campaign.toml` sha, the vendored blob shas and the outputs' SHA-256 ("Large outputs"). Coverage is measured against the plans given with `--plan`, one or more per host, or against a bare `--planned N` where there is no plan. A plan is either the `<stem>-plan-<host>.csv` that `run_experiments.py` writes beside its manifest at each launch, which names every factor and needs no configs afterwards, or `run_experiments.py --dry-run` output, which needs the configs tree and so must be saved before the host is reused. Rows planned on two hosts, as after a reassignment, count once. A file already in `PROVENANCE.json` keeps its other fields, a closed one is rewritten only with `--force`, and `--force` keeps a decision a person wrote.

`close --check` repeats every check on an archive: the vendored blobs against both the copies and the commit, the declaration's sha, the output sums, and that each recorded commit is still held. `--no-outputs` skips the sums on a machine without the outputs. Run it again after any rebase or split of the campaign's branch.

A person still does three things:

- Rename the directory to `experiments/<YYYY-MM-DD>-<name>/` before `close`, since the archive records paths.
- Write `decision`, which `close` leaves `null`, against the decision rule `PLAN.md` pre-registered, together with the question, endpoints and any deviation.
- If a C++ default flipped between the campaign running and the close, add it to the "Config vintage" note in `docs/dev/config-and-provenance.md`. An archived config only holds the keys a sweep overrode, so a changed default silently changes what every one of them means.

`campaign.toml` and `assignment.toml` stay in the archive, keeping the seed split reproducible; queue entries do not.

## Large outputs

No blob over 500 KiB enters history. A blob in history stays in every clone, and removing it rewrites every commit SHA that `PROVENANCE.json` files and results CSVs record. `scripts/check_blob_size.sh` enforces the limit, from `.githooks/pre-commit` on staged files and from CI over every pull request. Paths under `vendor/` are exempt.

A large output stays in its campaign directory in this machine's checkout, untracked, where `/experiments/*/*` in `.gitignore` already puts it. Never `git add -f` it. `close` sums every output it was given and every ignored file in the campaign directory into `OUTPUTS.sha256` beside `PROVENANCE.json`, which records that file's SHA-256, each collected file and each campaign-directory file by path and SHA-256, and each collected directory as a tree (file count, bytes and the SHA-256 of its lines of `OUTPUTS.sha256`). Any copy can therefore be checked, and the archive reads without the files.

The raw outputs on the hosts are lost once a host is restaged for another campaign, so back them up while the campaign runs:

```sh
python3 scripts/archive_campaign.py backup experiments/<campaign> --store <dir> \
    --from <host>:<checkout>/experiments/results-x --from <host>:<checkout>/experiments/results-x.csv \
    --from '<host>:<checkout>/experiments/results-x-manifest-*.json'
python3 scripts/archive_campaign.py backup --verify <dir>/<campaign>/<stamp>
```

Each run writes a new snapshot, `<store>/<campaign>/<UTC stamp>/<host>/<basename>`, with rsync hard-linking every file unchanged since the previous snapshot (`--link-dest`). An earlier snapshot is never written to, so a file deleted or rewritten on a host survives in the snapshots that saw it. `SHA256SUMS` in the snapshot is written last, and a snapshot without it is a backup that died and is removed by the next run. It is safe from cron while the campaign runs: a lock makes an overlapping run exit 0, rsync's "files vanished" exit is not a failure, and a file caught half-written is whole in the next snapshot. A source that fails is recorded in `SNAPSHOT.json` and makes the run exit 1, while the sources that answered are kept. `--verify` exits 1 on any changed, missing or unlisted file. Neither the store nor the hosts are fixed in the script; `--rsh` replaces the default `ssh -o BatchMode=yes`. A store on another machine replaces the hand-made `rsync -a` copies into the av2 and av3 checkouts.

The pool under `experiments/2026-11-09-fretish-order-pooled/members/` predates the limit and is still tracked, because that campaign's `pool` phase reads it from each host's checkout.

## Testing this

```sh
python3 scripts/test_campaign.py
python3 scripts/test_pooled.py
python3 scripts/test_aurus_campaign.py
python3 scripts/test_archive_campaign.py
```

`test_campaign.py` covers `campaign.py`; `test_archive_campaign.py` covers `archive_campaign.py` against temporary stores and a throwaway git repository, with one `host:path` source through a stub remote shell; `test_pooled.py` and `test_aurus_campaign.py` cover the phase scripts it calls. Each is a plain script, no pytest, that reports every failure together at the end; read the summary, not the first `FAIL`. None touches a lab machine: `PEREDUR_HOSTS_FILE` points at a temporary hosts file, remote output is captured, `collect` uses throwaway checkouts, and stage and queue paths use temporary git repositories with `PEREDUR_RUNNER_CMD`, `PEREDUR_FINGERPRINT_CMD`, `PEREDUR_POOL_CMD`, `PEREDUR_REDUCE_CMD` and `PEREDUR_AURUS_CMD` stubs that record their arguments. `test_aurus_campaign.py` runs `aurus_campaign.py` against a stub AuRUS checkout whose `unreal-repair.sh` writes an `out.txt`. `fingerprint_members.py` runs against a stub `fpdraw` and draw script. New launch-path code must be tested the same way.

`campaign.py` reads TOML through `tomllib`, which the hosts' Python 3.12 provides, and falls back to `tomli` on Python 3.10. Remote shell scripts never use bare globs, since zsh's `NOMATCH` aborts on an unmatched pattern and every later section vanishes in silence.
