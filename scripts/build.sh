#!/bin/bash
# usage: build.sh [zImage|dtbs|menuconfig|clean]
set -e

export ARCH=arm
export CROSS_COMPILE=arm-buildroot-linux-gnueabihf-
export PATH="$PATH:/home/book/100ask_imx6ull-sdk/ToolChain/arm-buildroot-linux-gnueabihf_sdk-buildroot/bin"

KERNEL_DIR="${KERNEL_DIR:-/home/book/100ask_imx6ull-sdk/Linux-4.9.88}"
DTS_NAME="imx6ull-hmi"

command -v "${CROSS_COMPILE}gcc" >/dev/null 2>&1 || {
    echo "${CROSS_COMPILE}gcc not found, check PATH"
    exit 1
}

cd "${KERNEL_DIR}"
if [ ! -f .config ]; then
    echo "${KERNEL_DIR}/.config not found"
    exit 1
fi

case "${1:-all}" in
menuconfig)
    make menuconfig
    ;;
clean)
    make clean
    ;;
zImage)
    make -j"$(nproc)" zImage
    echo "zImage: ${KERNEL_DIR}/arch/arm/boot/zImage"
    ;;
dtbs)
    make -j"$(nproc)" dtbs
    echo "dtb: ${KERNEL_DIR}/arch/arm/boot/dts/${DTS_NAME}.dtb"
    ;;
*)
    make -j"$(nproc)" zImage dtbs
    echo "zImage: ${KERNEL_DIR}/arch/arm/boot/zImage"
    echo "dtb: ${KERNEL_DIR}/arch/arm/boot/dts/${DTS_NAME}.dtb"
    ;;
esac
