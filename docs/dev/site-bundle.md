# Site bundle

[benmandrew.com](https://benmandrew.com) embeds PEREDUR's HTML documentation at `/docs/peredur/`. This repository's CI builds it and publishes it as a *site bundle*, a tarball on a GitHub release, and the site's CI copies the newest one in. The site's `scripts/projects/peredur.sh` depends on everything below, so a change to the layout or the URLs needs a matching change there.

## Release and assets

All assets sit on one long-lived prerelease tagged `site-bundle`, which is never deleted.

- `bundle-<sha>.tar.gz` is the bundle built from commit `<sha>`, the full 40-character hash.
- `bundle.sha` is one line, `<sha> <sha256>`, and names the newest bundle together with the SHA-256 of its tarball.

```
https://github.com/benmandrew/PEREDUR/releases/download/site-bundle/bundle.sha
https://github.com/benmandrew/PEREDUR/releases/download/site-bundle/bundle-<sha>.tar.gz
```

The site reads the commit from `bundle.sha` and never from `git ls-remote`. Most commits on `main` never get a bundle, and `main` moves before its bundle exists. A published tarball is never overwritten. GitHub cannot replace an asset in place, so moving the pointer deletes `bundle.sha` and uploads the new one; a read between the two gets a 404, which the site treats as "no new bundle".

## Tarball layout

```
docs/   the output of `nix build .#docs` (the Sphinx HTML, with the Doxygen
        API pages through Breathe)
```

There is no `site/`. The tarball's order, owners, modes and mtimes are fixed (`scripts/site_bundle.sh pack`), so the same docs always give the same bytes.

## When a bundle is published

The `site-bundle` job in `.github/workflows/ci.yml` runs only on a push to `main`, and only after every check job has passed or been skipped. It runs only when the push's diff reaches a root of `docsSrc` in `flake.nix`, or the flake itself; the `site_bundle` output of the `setup` job decides. It then:

1. builds `.#docs` and packs it;
2. publishes nothing when the tarball's SHA-256 equals the one `bundle.sha` holds, because the docs did not change (an edit to `docs/dev/`, for one);
3. publishes nothing when the pointer's commit is not behind this one, because the run for a later commit has already published;
4. uploads the tarball and moves `bundle.sha` to it;
5. deletes all but the newest 5 tarballs, never the one `bundle.sha` names.

Step 3 compares commits instead of checking that this one is still the head of `main`. `coverage-badge` pushes a badge commit to `main` while this job runs, and that commit starts no CI run, so a head check would leave the pointer behind whenever the badge moved. A pointer commit the compare API cannot find, after a force-push, counts as behind. Any other API failure fails the job without moving the pointer.

A failed build publishes nothing, so the site keeps the last good bundle.
