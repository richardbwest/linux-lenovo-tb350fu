#!/usr/bin/env bash
# Build an ARM64 Debian (trixie) Linux rootfs with Wayland desktop + Panfrost Mesa
# and write it to the target microSD card partition (ext4, label TB350FU_ROOT).
#
# Usage: sudo bash tb350fu/build_sdcard_rootfs.sh /dev/sdX
set -euo pipefail

if [ "$EUID" -ne 0 ]; then
    echo "Please run as root: sudo bash $0 /dev/sdX" >&2
    exit 1
fi

DEV="${1:?Usage: sudo bash $0 /dev/sdX (e.g. /dev/sda)}"
ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
KSTAGE="$ROOT_DIR/out/kstage"
MNT="/mnt/tb350fu-sd"

# Safety check: refuse to touch NVMe or root OS disk
case "$DEV" in
    /dev/nvme*|/dev/sda0)
        echo "REFUSING to touch $DEV (looks like an internal disk!)" >&2
        exit 1 ;;
esac

if [ ! -b "$DEV" ]; then
    echo "Block device $DEV does not exist." >&2
    exit 1
fi

if [ ! -d "$KSTAGE/lib/modules" ]; then
    echo "Kernel modules not found in $KSTAGE/lib/modules. Run build_kernel.sh first." >&2
    exit 1
fi

echo "=== Target SD card: $DEV ==="
lsblk -o NAME,SIZE,TRAN,MODEL,MOUNTPOINT "$DEV"

echo "=== 1. Unmounting any existing partitions on $DEV ==="
for p in "${DEV}"?*; do
    [ -b "$p" ] && umount "$p" 2>/dev/null || true
done

echo "=== 2. Partitioning $DEV (GPT, single ext4 partition TB350FU_ROOT) ==="
parted -s "$DEV" mklabel gpt
parted -s "$DEV" mkpart primary ext4 4MiB 100%
partprobe "$DEV" 2>/dev/null || true
sleep 2

PART="${DEV}1"
if [ ! -b "$PART" ]; then
    PART="${DEV}p1"
fi

echo "=== 3. Formatting $PART as ext4 (label TB350FU_ROOT) ==="
mkfs.ext4 -F -L TB350FU_ROOT "$PART"

mkdir -p "$MNT"
mount "$PART" "$MNT"
trap 'umount -R "$MNT" 2>/dev/null || true' EXIT

echo "=== 4. Bootstrapping Debian ARM64 (trixie) onto $PART ==="
debootstrap --arch=arm64 --foreign trixie "$MNT" http://deb.debian.org/debian
cp /usr/bin/qemu-aarch64-static "$MNT/usr/bin/"
chroot "$MNT" /debootstrap/debootstrap --second-stage

echo "=== 5. Installing kernel modules & configuring system ==="
cp -a "$KSTAGE/lib/modules" "$MNT/lib/"
mkdir -p "$MNT/lib/firmware"

cat > "$MNT/etc/apt/sources.list" <<'EOF'
deb http://deb.debian.org/debian trixie main contrib non-free non-free-firmware
deb http://deb.debian.org/debian trixie-updates main contrib non-free non-free-firmware
EOF

echo "tb350fu-linux" > "$MNT/etc/hostname"
cat > "$MNT/etc/hosts" <<'EOF'
127.0.0.1 localhost
127.0.1.1 tb350fu-linux
EOF

cat > "$MNT/etc/fstab" <<'EOF'
LABEL=TB350FU_ROOT  /  ext4  defaults,noatime  0  1
EOF

mount --bind /dev "$MNT/dev"
mount --bind /dev/pts "$MNT/dev/pts"
mount -t proc proc "$MNT/proc"
mount -t sysfs sysfs "$MNT/sys"

chroot "$MNT" /bin/bash -e <<'CHROOT_EOF'
export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get install -y --no-install-recommends \
    systemd-sysv udev dbus sudo openssh-server \
    network-manager wpasupplicant iproute2 iputils-ping \
    mesa-vulkan-drivers libgl1-mesa-dri libgles2 mesa-utils \
    wayland-protocols seatd \
    phosh phosh-core foot firefox-esr \
    i2c-tools evtest usbutils pciutils util-linux vim nano curl

# Create default user 'lenovo' (password 'lenovo') and root password 'lenovo'
echo "root:lenovo" | chpasswd
if ! id lenovo >/dev/null 2>&1; then
    useradd -m -G sudo,video,input,render,plugdev,netdev -s /bin/bash lenovo
    echo "lenovo:lenovo" | chpasswd
fi
sed -i 's/^#*PermitRootLogin.*/PermitRootLogin yes/' /etc/ssh/sshd_config
systemctl enable ssh NetworkManager phosh
CHROOT_EOF

# USB NCM gadget systemd service so we ALWAYS have SSH on 10.15.19.82 over USB!
cat > "$MNT/usr/local/sbin/tb350fu-usb-gadget.sh" <<'EOF'
#!/bin/sh
set -e
modprobe libcomposite 2>/dev/null || true
G=/sys/kernel/config/usb_gadget/tb350fu
UDC=$(ls /sys/class/udc 2>/dev/null | head -n1)
[ -n "$UDC" ] || exit 0
if [ ! -d "$G" ]; then
    mkdir -p "$G/strings/0x409" "$G/configs/c.1/strings/0x409" "$G/functions/ncm.usb0"
    echo 0x1d6b > "$G/idVendor"
    echo 0x0104 > "$G/idProduct"
    echo "Lenovo" > "$G/strings/0x409/manufacturer"
    echo "TB350FU Mainline Linux" > "$G/strings/0x409/product"
    echo "tb350fu-linux" > "$G/strings/0x409/serialnumber"
    echo "NCM" > "$G/configs/c.1/strings/0x409/configuration"
    echo "ee:b2:17:5c:b0:26" > "$G/functions/ncm.usb0/host_addr"
    echo "82:33:c4:62:3a:75" > "$G/functions/ncm.usb0/dev_addr"
    ln -s "$G/functions/ncm.usb0" "$G/configs/c.1/"
    echo "$UDC" > "$G/UDC"
fi
sleep 1
ip link set usb0 up || true
ip addr replace 10.15.19.82/24 dev usb0 || true
EOF
chmod +x "$MNT/usr/local/sbin/tb350fu-usb-gadget.sh"

cat > "$MNT/etc/systemd/system/tb350fu-usb-gadget.service" <<'EOF'
[Unit]
Description=TB350FU USB NCM Ethernet Gadget
After=sys-kernel-config.mount local-fs.target
Before=network.target ssh.service

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/local/sbin/tb350fu-usb-gadget.sh

[Install]
WantedBy=multi-user.target
EOF
ln -sf /etc/systemd/system/tb350fu-usb-gadget.service "$MNT/etc/systemd/system/multi-user.target.wants/tb350fu-usb-gadget.service"

rm -f "$MNT/usr/bin/qemu-aarch64-static"
sync
echo "=== DONE! Debian ARM64 + Phosh Wayland rootfs written to $PART ==="
