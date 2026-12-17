#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Puts what a machine needs for the hardware validation on a USB stick: the release
# artifacts of one architecture, their checksums, and the validation scripts
# (docs/hardware-validation.md section 5, live media). It never writes to a block device
# unless that device is named twice (--device and --yes-write-to) and its size and model
# have been printed. Without --yes-write-to it is a dry run: it prints what it would do.
#
#   stick.sh --artifacts DIR --into DIR            copy onto a stick that is already mounted
#   stick.sh --artifacts DIR --device /dev/sdX     dry run: print the device, the commands
#   stick.sh --artifacts DIR --device /dev/sdX --yes-write-to /dev/sdX
#                                                  make a new filesystem on the whole device
#                                                  (everything on it is lost) and copy
#
#   --artifacts   the directory of build-release.sh or of the release download: the
#                 tarballs, the .deb and *SHA256SUMS of one architecture.
#   --into        a directory (a mounted stick). Files are only added; one that exists is
#                 not overwritten.
#   --device      a whole disk, removable, not mounted, not the disk the system runs from.
#   --yes-write-to  the same device again: the one flag that lets the commands run (as root).
#   --allow-fixed-disk  accept a device the kernel does not call removable (a stick behind some
#                 adapters says it is fixed). The size and model are still printed and confirmed.
#
# Exit code: 0 done (or a dry run printed); 2 usage or a device that is refused (said why).
set -uo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

usage() {
  awk 'NR >= 4 && /^#/ {print} /^set /{exit}' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2
  exit 2
}
die() {
  echo "stick: $*" >&2
  exit 2
}

artifacts=""
into=""
device=""
confirm=""
fixed=0
while [ $# -gt 0 ]; do
  case "$1" in
    --artifacts) [ $# -ge 2 ] || usage; artifacts="$2"; shift 2 ;;
    --into) [ $# -ge 2 ] || usage; into="$2"; shift 2 ;;
    --device) [ $# -ge 2 ] || usage; device="$2"; shift 2 ;;
    --yes-write-to) [ $# -ge 2 ] || usage; confirm="$2"; shift 2 ;;
    --allow-fixed-disk) fixed=1; shift ;;
    *) usage ;;
  esac
done
[ -n "$artifacts" ] || usage
[ -d "$artifacts" ] || die "$artifacts is not a directory"
if [ -n "$confirm" ] && [ -z "$device" ]; then die "--yes-write-to goes with --device"; fi
if [ -n "$into" ] && [ -n "$device" ]; then die "give --into or --device, not both"; fi
if [ -z "$into" ] && [ -z "$device" ]; then usage; fi
if [ -n "$confirm" ] && [ "$confirm" != "$device" ]; then
  die "--yes-write-to $confirm does not name the same device as --device $device. Nothing was written."
fi

# What goes on the stick.
files=()
for f in "$artifacts"/*-static.tar.gz "$artifacts"/*-dynamic.tar.gz "$artifacts"/*.deb "$artifacts"/*SHA256SUMS; do
  [ -f "$f" ] && files+=("$f")
done
[ "${#files[@]}" -gt 0 ] || die "no loadforge tarball, .deb or SHA256SUMS in $artifacts"
for s in packaging/validate-all.sh packaging/validate-machine.sh packaging/test-deb.sh tools/capture-sysfs.sh \
  tools/check-t11.sh tools/summarize-validation.sh; do
  base="$(basename "$s")"
  if [ -f "$here/$base" ]; then files+=("$here/$base"); elif [ -f "$here/../$s" ]; then files+=("$here/../$s"); else die "$base is not beside this script or in the checkout"; fi
done
bytes=0
for f in "${files[@]}"; do bytes=$((bytes + $(stat -c %s "$f"))); done

readme="$(mktemp)"
trap 'rm -f "$readme"' EXIT
cat > "$readme" <<'TXT'
LoadForge hardware validation stick

On each machine (live medium or installed system), as a normal user:

  1. cp -r this directory to /tmp (or the machine's disk), cd into it.
  2. sha256sum -c *SHA256SUMS            every line must say OK
  3. ./validate-all.sh --artifact loadforge-*-static.tar.gz --label NAME --max-temperature 85
     (add --quick for a first contact of a few minutes; --no-ceiling if the machine has no
      temperature sensor the tool can read and you accept that)
  4. copy the one validation-NAME-*.tar.gz it prints back to this stick before you shut down.

docs/hardware-validation.md explains each step and what the results decide.
TXT
files+=("$readme")

copy_names() { # DIR: prints "SRC -> DIR/NAME" lines
  local f name
  for f in "${files[@]}"; do
    name="$(basename "$f")"
    [ "$f" = "$readme" ] && name="README-STICK.txt"
    echo "$f $1/$name"
  done
}

# ---- a stick that is already mounted -------------------------------------------------
if [ -n "$into" ]; then
  [ -d "$into" ] || die "$into is not a directory"
  while read -r src dst; do
    if [ -e "$dst" ]; then
      echo "stick: $dst exists; not overwritten"
    else
      cp "$src" "$dst" || die "cannot copy $src to $dst"
      echo "stick: $dst"
    fi
  done < <(copy_names "$into")
  sync
  echo "stick: done ($((bytes / 1048576 + 1)) MiB)"
  exit 0
fi

# ---- a device -------------------------------------------------------------------------
[ -b "$device" ] || die "$device is not a block device"
name="$(basename "$(readlink -f "$device")")"
info="$(lsblk -bdno SIZE,MODEL,TRAN,RM,TYPE "$device" 2> /dev/null | head -1)"
[ -n "$info" ] || die "lsblk cannot describe $device; nothing was done"
size="$(lsblk -bdno SIZE "$device" | head -1 | tr -d ' ')"
model="$(lsblk -dno MODEL "$device" | head -1 | sed 's/ *$//')"
type="$(lsblk -dno TYPE "$device" | head -1 | tr -d ' ')"
removable="$(cat "/sys/block/$name/removable" 2> /dev/null || echo 0)"
[ "$type" = disk ] || die "$device is a $type, not a whole disk: name the disk (for example /dev/sdb), not a partition"
[ "$removable" = 1 ] || [ "$fixed" -eq 1 ] || die "$device is not removable according to the kernel. If it is the stick, add --allow-fixed-disk and check the size and model below."
[ "${size:-0}" -gt 0 ] || die "$device reports a size of 0"
[ "$size" -le $((256 * 1024 * 1024 * 1024)) ] || die "$device is $((size / 1073741824)) GiB: larger than 256 GiB is not a stick. Refused."
[ "$size" -ge $((bytes * 2)) ] || die "$device is too small for $((bytes / 1048576 + 1)) MiB of files"
mounted="$(lsblk -nro MOUNTPOINT "$device" 2> /dev/null | grep -c .)"
[ "$mounted" -eq 0 ] || die "$device or one of its partitions is mounted ($(lsblk -nro MOUNTPOINT "$device" | grep . | tr '\n' ' ')): unmount it first"
root_source="$(findmnt -no SOURCE / 2> /dev/null || true)"
if [ -n "$root_source" ] && grep -qxF "$(basename "$root_source")" <<< "$(lsblk -nro NAME "$device" 2> /dev/null)"; then
  die "$device holds the system's root filesystem"
fi

echo "stick: device  $device"
echo "stick: size    $size bytes ($((size / 1073741824)) GiB)"
echo "stick: model   ${model:-unknown}"
echo "stick: removable=$removable   files: ${#files[@]} ($((bytes / 1048576 + 1)) MiB)"
mnt="/mnt/loadforge-stick"
commands=(
  "mkfs.ext4 -F -L LOADFORGE $device"
  "mkdir -p $mnt"
  "mount $device $mnt"
)
while read -r src dst; do commands+=("cp $src $dst"); done < <(copy_names "$mnt")
commands+=("sync" "umount $mnt")

if [ "$confirm" != "$device" ]; then
  echo "stick: DRY RUN. Nothing was written. The commands that would run, as root:"
  printf '  %s\n' "${commands[@]}"
  echo "stick: to run them, check the size and model above are your stick and add:  --yes-write-to $device"
  exit 0
fi

[ "$(id -u)" -eq 0 ] || die "writing to $device needs root: run it with sudo. Nothing was written."
echo "stick: writing to $device in 5 s (everything on it will be lost); press Ctrl-C to stop"
sleep 5
mkfs.ext4 -F -L LOADFORGE "$device" || die "mkfs failed; nothing was copied"
mkdir -p "$mnt"
mount "$device" "$mnt" || die "cannot mount $device"
while read -r src dst; do
  cp "$src" "$dst" || { umount "$mnt"; die "cannot copy $src"; }
done < <(copy_names "$mnt")
sync
umount "$mnt"
echo "stick: done; $device is labelled LOADFORGE"
