#!/bin/sh -ex

# 空の FAT32 ディスクイメージを作り、ブートローダと（あれば）もう1つのファイルを入れる
#   $1: 作るディスクイメージ（例: ./disk.img）
#   $2: マウント先のディレクトリ（例: ./mnt）
#   $3: ブートローダの .efi ファイル
#   $4: 追加で入れるファイル（例: kernel.elf）。省略してもよい

if [ $# -lt 3 ]
then
    echo "Usage: $0 <image name> <mount point> <.efi file> [another file]"
    exit 1
fi

DEVENV_DIR=$(dirname "$0")
DISK_IMG=$1
MOUNT_POINT=$2
EFI_FILE=$3
ANOTHER_FILE=$4

if [ ! -f $EFI_FILE ]
then
    echo "No such file: $EFI_FILE"
    exit 1
fi

# 前回のイメージを消して、0 で埋まった 200 MiB のファイルを作る
rm -f $DISK_IMG
qemu-img create -f raw $DISK_IMG 200M

# FAT32 でフォーマットする（ラベル MIKAN OS、1 クラスタ 2 セクタ、FAT 2 つ、予約 32 セクタ）
mkfs.fat -n 'MIKAN OS' -s 2 -f 2 -R 32 -F 32 $DISK_IMG

# マウントして、UEFI が自動で起動する EFI/BOOT/BOOTX64.EFI としてブートローダを置く
$DEVENV_DIR/mount_image.sh $DISK_IMG $MOUNT_POINT
sudo mkdir -p $MOUNT_POINT/EFI/BOOT
sudo cp $EFI_FILE $MOUNT_POINT/EFI/BOOT/BOOTX64.EFI
if [ "$ANOTHER_FILE" != "" ]
then
    sudo cp $ANOTHER_FILE $MOUNT_POINT/
fi

# 書き込みを disk.img に反映させてから外す
sleep 0.5
sudo umount $MOUNT_POINT
