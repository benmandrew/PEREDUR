#!/bin/bash
#
# Pack and publish the site bundle: the HTML documentation that benmandrew.com
# embeds at /docs/peredur/. The layout and the release that hold it are a
# contract with the site's build; docs/dev/site-bundle.md describes both.
#
# Usage:
#   site_bundle.sh pack <docs-dir> <out-dir> <sha>
#       Write <out-dir>/bundle-<sha>.tar.gz from the built docs and print its
#       path. The same files always give the same bytes.
#   site_bundle.sh publish <tarball> <sha>
#       Upload the tarball to the site-bundle release and move bundle.sha to it,
#       unless the docs are unchanged or a later commit is already published.
#       Then delete old tarballs.
#
# publish needs gh, authenticated with contents: write, and GH_REPO set to
# owner/name. TAR overrides the tar binary (GNU tar; gtar on macOS).
set -euo pipefail

TAG="site-bundle"
KEEP=5
TAR="${TAR:-tar}"

pack() {
    local docs=$1 out=$2 sha=$3
    if [ ! -f "$docs/index.html" ]; then
        echo "error: $docs/index.html missing; the docs build did not run" >&2
        exit 1
    fi

    local stage
    stage=$(mktemp -d)
    mkdir -p "$stage/docs" "$out"
    cp -R "$docs/." "$stage/docs/"
    # Nix store files are read-only, and the copies keep that mode.
    chmod -R u+w "$stage"

    # Fixed order, owner, mode and mtime, so unchanged docs give a
    # byte-identical tarball and publish can tell that nothing moved. The
    # mtime is the Nix store's, not the commit's.
    local tarball="$out/bundle-$sha.tar.gz"
    "$TAR" -C "$stage" --sort=name --owner=0 --group=0 --numeric-owner \
        --mode=u=rwX,go=rX --mtime=@1 -cf - docs |
        gzip -9n >"$tarball"
    rm -rf "$stage"
    echo "$tarball"
}

# Print the SHA-256 of a release asset, downloading it.
asset_sha256() {
    local name=$1 dir
    dir=$(mktemp -d)
    gh release download "$TAG" --pattern "$name" --dir "$dir"
    sha256sum "$dir/$name" | cut -d' ' -f1
    rm -rf "$dir"
}

publish() {
    local tarball=$1 sha=$2 name digest
    name=$(basename "$tarball")
    digest=$(sha256sum "$tarball" | cut -d' ' -f1)

    if ! gh release view "$TAG" >/dev/null 2>&1; then
        gh release create "$TAG" --prerelease --latest=false \
            --target "$sha" --title "Site bundle" \
            --notes "Built documentation for benmandrew.com. \
bundle.sha names the newest bundle; see docs/dev/site-bundle.md."
    fi

    local pointer="" current="" current_digest=""
    if pointer=$(gh release download "$TAG" --pattern bundle.sha --output - 2>/dev/null); then
        read -r current current_digest <<<"$pointer"
    fi

    # Most pushes leave the docs alone. Publishing their bytes again under a
    # new commit would make the site rebuild for nothing.
    if [ "$digest" = "$current_digest" ]; then
        echo "docs unchanged since ${current:0:12}; publishing nothing"
        return 0
    fi

    # The pointer only moves forward along main. A check against the head of
    # main would stop it whenever coverage-badge pushes a badge commit, which
    # starts no CI run and so never gets a bundle of its own. A pointer commit
    # that compare cannot find (main was force-pushed) counts as behind us; any
    # other failure stops here, so an API error never moves the pointer back.
    if [ -n "$current" ]; then
        local status err
        err=$(mktemp)
        if ! status=$(gh api "repos/$GH_REPO/compare/$current...$sha" --jq .status 2>"$err"); then
            if ! grep -q 'HTTP 404' "$err"; then
                cat "$err" >&2
                exit 1
            fi
            status=missing
        fi
        rm -f "$err"
        case "$status" in
        behind | identical)
            echo "bundle.sha names ${current:0:12}, and ${sha:0:12} is not ahead of it ($status); leaving it"
            return 0
            ;;
        esac
    fi

    # A published tarball is never replaced: a reader may be downloading it.
    # One is already there only if an earlier attempt for this commit stopped
    # before moving the pointer.
    if gh release view "$TAG" --json assets --jq '.assets[].name' | grep -qxF "$name"; then
        echo "$name already published; reusing it"
        digest=$(asset_sha256 "$name")
    else
        gh release upload "$TAG" "$tarball"
    fi

    local dir
    dir=$(mktemp -d)
    echo "$sha $digest" >"$dir/bundle.sha"
    gh release upload "$TAG" "$dir/bundle.sha" --clobber
    rm -rf "$dir"
    echo "bundle.sha -> $sha $digest"

    # Keep the newest $KEEP tarballs, and always the one bundle.sha names.
    gh release view "$TAG" --json assets \
        --jq '.assets | map(select(.name | test("^bundle-[0-9a-f]{40}\\.tar\\.gz$")))
              | sort_by(.createdAt) | reverse | .[].name' |
        tail -n +$((KEEP + 1)) |
        while read -r old; do
            if [ "$old" = "bundle-$sha.tar.gz" ]; then
                continue
            fi
            echo "deleting $old"
            gh release delete-asset "$TAG" "$old" --yes
        done
}

case "${1:-}" in
pack)
    shift
    pack "$@"
    ;;
publish)
    shift
    publish "$@"
    ;;
*)
    echo "usage: $0 pack <docs-dir> <out-dir> <sha>" >&2
    echo "       $0 publish <tarball> <sha>" >&2
    exit 2
    ;;
esac
