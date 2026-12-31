#!/bin/sh
# Makes a loop-mounted file system for the file system tests (CI, Linux runners with sudo; plan M1.8, Task 6).
# Usage: tools/build/ci-make-fs.sh <ext4|xfs|btrfs|vfat|exfat> [size in MiB]      prints the directory for the tests on its last line
#        tools/build/ci-make-fs.sh --unmount <fs>
# The runner user owns the files: FAT and exFAT get uid, gid and umask as mount options, the others a chown of the mount point.
set -eu
if [ "${1:-}" = "--unmount" ]; then
  fs=$2
  mount_point="/mnt/ag4-$fs"
  sudo umount "$mount_point" 2> /dev/null || true
  for device in $(losetup -j "${RUNNER_TEMP:-/tmp}/ag4-$fs.img" 2> /dev/null | cut -d: -f1); do sudo losetup -d "$device" || true; done
  exit 0
fi
fs=${1:?usage: ci-make-fs.sh <ext4|xfs|btrfs|vfat|exfat> [size in MiB]}
size=${2:-512}
image="${RUNNER_TEMP:-/tmp}/ag4-$fs.img"
mount_point="/mnt/ag4-$fs"
uid=$(id -u)
gid=$(id -g)
log() { echo "ci-make-fs: $*" >&2; }

case "$fs" in
  ext4) packages=""; make="mkfs.ext4 -q"; options="" ;;
  xfs) packages="xfsprogs"; make="mkfs.xfs -q"; options="" ;;
  btrfs) packages="btrfs-progs"; make="mkfs.btrfs -q"; options="" ;;
  vfat) packages="dosfstools"; make="mkfs.vfat -F 32"; options="uid=$uid,gid=$gid,umask=022,shortname=mixed,utf8" ;;
  exfat) packages="exfatprogs"; make="mkfs.exfat"; options="uid=$uid,gid=$gid,umask=022" ;;
  *) log "unknown file system '$fs'"; exit 2 ;;
esac

if [ -n "$packages" ]; then sudo apt-get install -y -qq $packages > /dev/null; fi
# /proc/filesystems lists a driver only when it is loaded, so it is loaded first
if [ "$fs" = "exfat" ] && ! grep -qw exfat /proc/filesystems && ! sudo modprobe exfat 2> /dev/null; then
  # the kernel of some hosted runners has no exfat driver; the extra modules of its package have one
  sudo apt-get install -y -qq "linux-modules-extra-$(uname -r)" > /dev/null
  sudo modprobe exfat
fi

rm -f "$image"
truncate -s "${size}M" "$image"
device=$(sudo losetup -f --show "$image")
log "$image is $device"
sudo $make "$device" > /dev/null
sudo mkdir -p "$mount_point"
if [ -n "$options" ]; then
  sudo mount -o "$options" "$device" "$mount_point"
else
  sudo mount "$device" "$mount_point"
  sudo chown "$uid:$gid" "$mount_point"
fi
log "mounted: $(findmnt -no FSTYPE,OPTIONS "$mount_point")"
mkdir -p "$mount_point/ag4-roots"
echo "$mount_point/ag4-roots"
