#!/bin/bash
# usage: flash.sh /dev/sdX [image.img]
set -e

KERNEL_DIR="${KERNEL_DIR:-/home/book/100ask_imx6ull-sdk/Linux-4.9.88}"
IMXDOWNLOAD="${IMXDOWNLOAD:-/home/book/100ask_imx6ull-sdk/ToolChain/imxdownload}"
ZIMAGE="${KERNEL_DIR}/arch/arm/boot/zImage"
DEV="$1"
IMG="${2:-}"

usage() {
    echo "usage: $0 <sd-device> [image.img]"
    echo "  example: lsblk && sudo $0 /dev/sdb"
}

if [ -z "$DEV" ] || [ "$DEV" = "--help" ]; then
    usage
    exit 0
fi

if [ ! -b "$DEV" ]; then
    echo "$DEV is not a block device"
    exit 1
fi

if [ "$DEV" = "/dev/sda" ] || [ "$DEV" = "/dev/nvme0n1" ]; then
    echo "refusing to write $DEV (looks like the system disk)"
    exit 1
fi

lsblk -no NAME,SIZE,TYPE,MOUNTPOINT "$DEV" 2>/dev/null || true

if [ -z "$IMG" ]; then
    [ -f "$ZIMAGE" ] || { echo "$ZIMAGE not found"; exit 1; }
    [ -x "$IMXDOWNLOAD" ] || { echo "$IMXDOWNLOAD not found"; exit 1; }
    sudo "$IMXDOWNLOAD" "$ZIMAGE" "$DEV"
else
    [ -f "$IMG" ] || { echo "$IMG not found"; exit 1; }
    read -r -p "write $IMG to $DEV? [y/N] " ans
    case "$ans" in
    y|Y) ;;
    *) exit 0 ;;
    esac
    sudo dd if="$IMG" of="$DEV" bs=4M conv=fsync status=progress
    sync
fi

echo "done"
