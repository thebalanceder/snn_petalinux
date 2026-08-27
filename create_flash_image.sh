#!/bin/bash
set -e

# ============================================================
# PetaLinux SD Card Image Creator for Raspberry Pi Imager
# ============================================================

IMGSRC=/home/test/Downloads/snn/images/linux
IMGOUT=/home/test/Downloads/snn/images/linux/petalinux.img

BOOT_SIZE=512
ROOTFS_SIZE=1024

echo "Creating flashable image: ${IMGOUT}"
echo "Boot partition: ${BOOT_SIZE} MB"
echo "Rootfs partition: ${ROOTFS_SIZE} MB"

# Verify required files exist
for f in BOOT.BIN boot.scr image.ub rootfs.tar.gz; do
    if [ ! -f "${IMGSRC}/${f}" ]; then
        echo "ERROR: Missing ${IMGSRC}/${f}"
        echo "Run: petalinux-package --boot --fsbl images/linux/zynqmp_fsbl.elf --fpga images/linux/design_1_wrapper.bit --pmuufw images/linux/pmufw.elf --u-boot"
        exit 1
    fi
done

# Create empty disk image
TOTAL_MB=$((BOOT_SIZE + ROOTFS_SIZE + 2))
dd if=/dev/zero of=${IMGOUT} bs=1M count=${TOTAL_MB} status=progress

# Partition table (MBR for ZynqMP boot ROM)
parted -s ${IMGOUT} mklabel msdos
parted -s ${IMGOUT} mkpart primary fat32 1MiB $((BOOT_SIZE + 1))MiB
parted -s ${IMGOUT} mkpart primary ext4 $((BOOT_SIZE + 1))MiB 100%

# Setup loop device
LOOP=$(sudo losetup -fP --show ${IMGOUT})
echo "Using loop device: ${LOOP}"

# Format partitions
echo "Formatting boot partition (FAT32)..."
sudo mkfs.vfat -F 32 -n boot ${LOOP}p1
echo "Formatting rootfs partition (ext4)..."
sudo mkfs.ext4 -F -L root ${LOOP}p2

# Mount and copy
sudo mkdir -p /tmp/sd_boot /tmp/sd_root
sudo mount ${LOOP}p1 /tmp/sd_boot
sudo mount ${LOOP}p2 /tmp/sd_root

echo "Copying boot files..."
sudo cp ${IMGSRC}/BOOT.BIN /tmp/sd_boot/
sudo cp ${IMGSRC}/boot.scr /tmp/sd_boot/
sudo cp ${IMGSRC}/image.ub /tmp/sd_boot/
if [ -f "${IMGSRC}/uEnv.txt" ]; then
    sudo cp ${IMGSRC}/uEnv.txt /tmp/sd_boot/
    echo "  uEnv.txt copied (forces bootargs via U-Boot env)"
fi
if [ -f "${IMGSRC}/design_1_wrapper.bit.bin" ]; then
    sudo cp ${IMGSRC}/design_1_wrapper.bit.bin /tmp/sd_boot/
    echo "  Bitstream copied to boot partition"
fi

echo "Copying rootfs (this may take a while)..."
sudo tar -xzf ${IMGSRC}/rootfs.tar.gz -C /tmp/sd_root/

# Install FPGA bitstream to firmware directory
if [ -f "${IMGSRC}/design_1_wrapper.bit.bin" ]; then
    sudo mkdir -p /tmp/sd_root/lib/firmware
    sudo cp ${IMGSRC}/design_1_wrapper.bit.bin /tmp/sd_root/lib/firmware/
    echo "  Bitstream installed to /lib/firmware/"
fi

echo "Syncing..."
sudo sync

# Unmount and detach
sudo umount /tmp/sd_boot
sudo umount /tmp/sd_root
sudo losetup -d ${LOOP}
sudo rmdir /tmp/sd_boot /tmp/sd_root

echo ""
echo "============================================"
echo "Image created: ${IMGOUT}"
ls -lh ${IMGOUT}
echo "============================================"
echo "Now flash it with:"
echo "  Raspberry Pi Imager -> Choose OS -> Use custom -> select petalinux.img"
echo "============================================"
