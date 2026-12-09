#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
KSRC="${KSRC:-$PWD/linux-7.3.3}"
OUT_DIR="$ROOT_DIR/out"
INITRAMFS_DIR="$ROOT_DIR/tb350fu/initramfs"
INITRAMFS_CPIO="$KSRC/usr/tb350fu_initramfs.cpio"
DTS_SRC="$ROOT_DIR/tb350fu/dts/mt8781-lenovo-tb350fu.dts"
DTS_DST="$KSRC/arch/arm64/boot/dts/mediatek/mt8781-lenovo-tb350fu.dts"

mkdir -p "$OUT_DIR"

echo "=== 1. Building embedded initramfs CPIO ==="
chmod +x "$INITRAMFS_DIR/init" "$INITRAMFS_DIR/bin/busybox"
(cd "$INITRAMFS_DIR" && find . | LC_ALL=C sort | cpio -o -H newc -R 0:0 --quiet) > "$INITRAMFS_CPIO"
ls -lh "$INITRAMFS_CPIO"

echo "=== 2. Installing TB350FU DTS & wiring head.S ==="
cp "$DTS_SRC" "$DTS_DST"
if ! grep -q "mt8781-lenovo-tb350fu.dtb" "$KSRC/arch/arm64/boot/dts/mediatek/Makefile"; then
    echo 'dtb-$(CONFIG_ARCH_MEDIATEK) += mt8781-lenovo-tb350fu.dtb' >> "$KSRC/arch/arm64/boot/dts/mediatek/Makefile"
fi
sed -i 's|arch/arm64/boot/dts/mediatek/mt8781-zinwa-q25.dtb|arch/arm64/boot/dts/mediatek/mt8781-lenovo-tb350fu.dtb|g' "$KSRC/arch/arm64/kernel/head.S"

echo "=== 3. Configuring Linux 7.3.3 for TB350FU ==="
cp "$ROOT_DIR/refs/zinwa-q25-linux/cachyos/config-mt6789-mainline-7.3.aarch64" "$KSRC/.config"
"$KSRC/scripts/config" --file "$KSRC/.config" \
    --set-str CONFIG_LOCALVERSION "-tb350fu" \
    --set-str CONFIG_INITRAMFS_SOURCE "usr/tb350fu_initramfs.cpio" \
    --enable CONFIG_BLK_DEV_INITRD \
    --enable CONFIG_INITRAMFS_COMPRESSION_GZIP \
    --enable CONFIG_EXT4_FS \
    --enable CONFIG_VFAT_FS \
    --enable CONFIG_DEVMEM \
    --disable CONFIG_STRICT_DEVMEM \
    --enable CONFIG_I2C_HID_CORE \
    --enable CONFIG_I2C_HID_OF \
    --enable CONFIG_HID_MULTITOUCH \
    --enable CONFIG_HID_GENERIC \
    --enable CONFIG_INPUT_EVDEV \
    --enable CONFIG_MMC \
    --enable CONFIG_MMC_BLOCK \
    --enable CONFIG_MMC_MTK \
    --enable CONFIG_SCSI_UFSHCD \
    --enable CONFIG_SCSI_UFSHCD_PLATFORM \
    --enable CONFIG_SCSI_UFS_MEDIATEK \
    --enable CONFIG_USB_GADGET \
    --enable CONFIG_USB_LIBCOMPOSITE \
    --enable CONFIG_USB_U_ETHER \
    --enable CONFIG_USB_F_NCM \
    --enable CONFIG_USB_CONFIGFS \
    --enable CONFIG_USB_CONFIGFS_NCM \
    --enable CONFIG_USB_CONFIGFS_RNDIS \
    --enable CONFIG_USB_MUSB_HDRC \
    --enable CONFIG_USB_MUSB_DUAL_ROLE \
    --enable CONFIG_USB_MUSB_MEDIATEK \
    --enable CONFIG_PHY_MTK_TPHY \
    --enable CONFIG_BACKLIGHT_KTZ8866 \
    --enable CONFIG_CHARGER_BQ25890 \
    --enable CONFIG_FUEL_GAUGE_MM8013 \
    --enable CONFIG_POWER_RESET_MT6323 \
    --enable CONFIG_SPI_MT65XX \
    --module CONFIG_TOUCHSCREEN_HIMAX_HX83102J_SPI \
    --module CONFIG_SPI_SPIDEV \
    --enable CONFIG_SOUND \
    --enable CONFIG_SND \
    --enable CONFIG_SND_SOC \
    --module CONFIG_SND_SOC_MT8186 \
    --module CONFIG_SND_SOC_MT6789_MT6366 \
    --module CONFIG_SND_SOC_MT6358 \
    --module CONFIG_SND_SOC_AW88395 \
    --module CONFIG_SND_SOC_AW88395_LIB \
    --enable CONFIG_FB_SIMPLE \
    --enable CONFIG_DRM_SIMPLEDRM \
    --enable CONFIG_FRAMEBUFFER_CONSOLE \
    --enable CONFIG_VT \
    --enable CONFIG_VT_CONSOLE \
    --enable CONFIG_DEVTMPFS \
    --enable CONFIG_DEVTMPFS_MOUNT

MK=(make -C "$KSRC" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- LOCALVERSION= -j"$(nproc)")
"${MK[@]}" olddefconfig

echo "=== 4. Compiling mt8781-lenovo-tb350fu.dtb ==="
"${MK[@]}" mediatek/mt8781-lenovo-tb350fu.dtb
touch "$KSRC/arch/arm64/kernel/head.S"

echo "=== 5. Compiling Image.gz and modules ==="
"${MK[@]}" Image.gz modules

echo "=== 6. Staging kernel + modules ==="
TMP_STAGE="${TMP_STAGE:-/tmp/tb350fu-kstage}"
rm -rf "$TMP_STAGE" "$OUT_DIR/kstage"
mkdir -p "$TMP_STAGE/boot"
"${MK[@]}" INSTALL_MOD_PATH="$TMP_STAGE" INSTALL_MOD_STRIP=1 modules_install >/dev/null
cp -a "$TMP_STAGE" "$OUT_DIR/kstage"
cp "$KSRC/arch/arm64/boot/Image.gz" "$OUT_DIR/Image.gz"
cp "$KSRC/arch/arm64/boot/dts/mediatek/mt8781-lenovo-tb350fu.dtb" "$OUT_DIR/mt8781-lenovo-tb350fu.dtb"

echo "=== 7. Packaging Android boot header v4 + AVB hash footer ==="
# Dummy tiny ramdisk (real initramfs is embedded in kernel Image.gz!)
printf '\0' | gzip -9n > "$OUT_DIR/empty-ramdisk.cpio.gz"
python3 "$ROOT_DIR/tools/aosp/mkbootimg.py" \
    --header_version 4 \
    --os_version 12.0.0 \
    --os_patch_level 2099-12 \
    --kernel "$OUT_DIR/Image.gz" \
    --ramdisk "$OUT_DIR/empty-ramdisk.cpio.gz" \
    --cmdline "" \
    --output "$OUT_DIR/boot-tb350fu.img"

python3 "$ROOT_DIR/tools/aosp/avbtool.py" add_hash_footer \
    --image "$OUT_DIR/boot-tb350fu.img" \
    --partition_name boot \
    --partition_size $((64 * 1024 * 1024)) \
    --algorithm NONE

python3 "$ROOT_DIR/tools/aosp/avbtool.py" info_image --image "$OUT_DIR/boot-tb350fu.img" | sed -n '1,14p'
ls -lh "$OUT_DIR/Image.gz" "$OUT_DIR/boot-tb350fu.img"
echo "=== BUILD COMPLETE! ==="
