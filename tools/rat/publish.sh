#!/bin/sh
# usage: publish.sh <package folder> <arch>
#
# put the packages, index.conf and index.conf.sig of a folder (made by
# make repo) on the GitHub release packages-<arch> of the ginnOS
# repository, with gh. the release is made when it is not there. a .rat
# file of the release that is not in the folder is deleted, so the
# release has the packages of the index and no others.
set -eu

folder="${1:?usage: publish.sh <package folder> <arch>}"
arch="${2:?usage: publish.sh <package folder> <arch>}"
tag="packages-$arch"

for f in index.conf index.conf.sig; do
    [ -f "$folder/$f" ] || { echo "publish: $folder/$f is missing (run make repo)" >&2; exit 1; }
done
# a pre-release, because GitHub shows the newest full release as "Latest"
# when there is no other, and a package release is not a ginnOS release
if ! gh release view "$tag" >/dev/null 2>&1; then
    gh release create "$tag" --title "Packages for $arch" --prerelease \
        --notes "rat packages for $arch. rat downloads them; see docs/use/packages.md."
fi
# the packages first and the index last, so a rat that reads the new index finds its files
gh release upload "$tag" --clobber "$folder"/*.rat
gh release upload "$tag" --clobber "$folder/index.conf.sig" "$folder/index.conf"
for asset in $(gh release view "$tag" --json assets -q '.assets[].name'); do
    case "$asset" in
    *.rat) [ -f "$folder/$asset" ] || gh release delete-asset "$tag" "$asset" --yes ;;
    esac
done
echo "publish: $tag has $(ls "$folder"/*.rat | wc -l | tr -d ' ') packages"
