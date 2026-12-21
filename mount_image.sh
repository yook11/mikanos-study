#!/bin/sh -ex

# ディスクイメージをディレクトリにマウントする
#   $1: マウントするディスクイメージ（例: ./disk.img）
#   $2: マウント先のディレクトリ（例: ./mnt）。なければ作る

if [ $# -lt 2 ]
then
    echo "Usage: $0 <image name> <mount point>"
    exit 1
fi

DISK_IMG=$1
MOUNT_POINT=$2

if [ ! -f $DISK_IMG ]
then
    echo "No such file: $DISK_IMG"
    exit 1
fi

mkdir -p $MOUNT_POINT
sudo mount -o loop $DISK_IMG $MOUNT_POINT
