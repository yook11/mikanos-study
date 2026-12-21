#!/bin/sh -ex

# ディスクイメージを1台目のハードディスクとしてつないで QEMU を起動する
#   $1: 起動するディスクイメージ（例: ./disk.img）
# 追加の QEMU オプションは環境変数 QEMU_OPTS で渡せる
#   例: QEMU_OPTS="-d int,cpu_reset -no-reboot -D qemu.log" ./run_image.sh disk.img

if [ $# -lt 1 ]
then
    echo "Usage: $0 <image name>"
    exit 1
fi

# UEFI ファームウェア（OVMF）は osbook の開発環境に入っているものを使う
OVMF_DIR=$HOME/osbook/devenv
DISK_IMG=$1

if [ ! -f $DISK_IMG ]
then
    echo "No such file: $DISK_IMG"
    exit 1
fi

qemu-system-x86_64 \
    -m 1G \
    -drive if=pflash,format=raw,readonly,file=$OVMF_DIR/OVMF_CODE.fd \
    -drive if=pflash,format=raw,file=$OVMF_DIR/OVMF_VARS.fd \
    -drive if=ide,index=0,media=disk,format=raw,file=$DISK_IMG \
    -device nec-usb-xhci,id=xhci \
    -device usb-mouse -device usb-kbd \
    -monitor stdio \
    $QEMU_OPTS
