# AGENTS.md — AI Agent Installation & Porting Guide (`Lenovo Tab P11 Gen 2 / TB350FU`)

This file gives **Antigravity**, **Cursor / Grok Build**, and other autonomous coding agents exact, verified instructions for building, flashing, configuring, and troubleshooting mainline **Linux 7.3.3 + Debian 13 (Trixie) ARM64** on the **Lenovo Tab P11 (2nd Gen, Wi-Fi model `TB350FU`, MediaTek MT8781 / MT6789)**.

---

## 1. Non-Negotiable Safety Guardrails

Read and enforce these rules before running **any** flashing or partitioning command:

1. **NEVER touch bootloader, modem, or calibration partitions:**
   - Strictly forbidden to erase or write: `preloader`, `lk_a`, `lk_b`, `vendor_boot_a`, `vendor_boot_b`, `dtbo_a`, `dtbo_b`, `vbmeta_a`, `vbmeta_b`, `nvram`, `proinfo`, `seccfg`, `protect1`, `protect2`, `persist`.
   - **Only** `boot_a` (and the user's chosen Linux rootfs partition, e.g. an SD card or `userdata` `/dev/sdc61`) should ever be written.
2. **Require a verified stock `boot.img` backup first:**
   - Before flashing `boot_a`, confirm the user has a backed-up copy of their stock Android `boot.img` (e.g. via `mtkclient` or official Lenovo firmware) so they can restore Android at any time with `fastboot flash boot_a stock_boot.img`.
3. **Never run Linux Kbuild inside a directory whose path contains spaces:**
   - Always place the kernel source tree (`linux-7.3.3`) and staging directory in a space-free path (e.g. `/tmp/tb350fu-build/linux-7.3.3` or `~/src/linux-7.3.3`).
4. **Confirm destructive steps with the user:**
   - Always ask the user for explicit confirmation before running `fastboot flash`, `mkfs.ext4`, or formatting internal UFS storage.

---

## 2. Host Prerequisites (Ubuntu / Debian x86_64 or ARM64 Linux Host)

Install the required host packages before starting:

```bash
sudo apt-get update
sudo apt-get install -y \
  git build-essential bc bison flex libssl-dev libelf-dev dwarves \
  gcc-aarch64-linux-gnu device-tree-compiler cpio xz-utils \
  android-sdk-libsparse-utils fastboot adb mkbootimg \
  debootstrap qemu-user-static parted dosfstools e2fsprogs
```

---

## 3. Step-by-Step Installation Runbook

### Phase 1 — Backup & Proprietary Firmware Extraction

Proprietary firmware binaries are **not** included in this repository. Help the user extract them from their tablet's stock `vendor` / `vendor_dlkm` partition (or `mtkclient` dump) and place them into a local `firmware/` staging folder:

| Target Path on Tablet (`/lib/firmware/...`) | Source / Purpose |
| --- | --- |
| `/lib/firmware/Himax_firmware_boe_2.bin` | Stock `vendor/firmware/` — Himax HX83102J SPI Zero-Flash touchscreen (BOE panel; check `atag,videolfb` in stock DTB if another panel variant is fitted) |
| `/lib/firmware/aw88395_acf.bin` | Copied from stock `aw883xx_acf.bin` — Awinic AW88394 quad-speaker DSP calibration |
| `/lib/firmware/mediatek/WIFI_RAM_CODE_MT7902_1.bin` | Upstream `linux-firmware` / MediaTek MT7902/MT7921S Wi-Fi |
| `/lib/firmware/mediatek/WIFI_MT7902_patch_mcu_1_1_hdr.bin` | Upstream `linux-firmware` / MediaTek Wi-Fi MCU patch |
| `/lib/firmware/mediatek/BT_RAM_CODE_MT7902_1_1_hdr.bin` | Stock `vendor/firmware/` or `linux-firmware` — Bluetooth RAM code |
| `/lib/firmware/mediatek/bt_mt7902_1_1.cfg` | Stock `vendor/firmware/` — Bluetooth config |

---

### Phase 2 — Build Mainline Linux 7.3.3 Kernel & `boot.img`

1. Download and extract mainline **Linux 7.3.3** into a **space-free path** (e.g. `~/src/linux-7.3.3`).
2. Copy this repository's Device Tree and drivers into the kernel tree:
   - `dts/mt8781-lenovo-tb350fu.dts` → `arch/arm64/boot/dts/mediatek/mt8781-lenovo-tb350fu.dts` (and add `dtb-$(CONFIG_ARCH_MEDIATEK) += mt8781-lenovo-tb350fu.dtb` to `arch/arm64/boot/dts/mediatek/Makefile`).
   - `drivers/input/himax_hx83102j_spi.c` → `drivers/input/touchscreen/himax_hx83102j_spi.c` (wire into `Kconfig` & `Makefile` as `CONFIG_TOUCHSCREEN_HIMAX_HX83102J_SPI=m`).
   - `drivers/sound/mt6789-mt6366.c` → `sound/soc/mediatek/mt6789/mt6789-mt6366.c` (ensure MT6789 AFE support + `CONFIG_SND_SOC_AW88395=m` are enabled).
3. Run the cross-build script:
   ```bash
   KSRC=~/src/linux-7.3.3 TMP_STAGE=/tmp/tb350fu-kstage ./scripts/build_kernel.sh
   ```
   This builds `Image.gz` + `mt8781-lenovo-tb350fu.dtb`, installs kernel modules, and packs an Android `boot.img` using `scripts/initramfs-init`.

---

### Phase 3 — Build Debian 13 (Trixie) ARM64 Rootfs

Start with a microSD card first (safest way to test before touching internal UFS):

1. Review `scripts/build_sdcard_rootfs.sh` and adjust target block device / hostname / user password as desired.
2. Build the rootfs, copy kernel modules (`/lib/modules/7.3.3-*`) and the extracted `/lib/firmware/*` files into the rootfs.
3. Copy the audio configs into the rootfs:
   - `audio/ucm2/Lenovo/TB350FU/` → `/usr/share/alsa/ucm2/Lenovo/TB350FU/`
   - `audio/wireplumber/50-tb350fu-alsa.conf` → `/etc/wireplumber/wireplumber.conf.d/50-tb350fu-alsa.conf`
   - `audio/modules-load.d/tb350fu.conf` → `/etc/modules-load.d/tb350fu.conf`
4. Copy the hardware udev & environment configs into the rootfs:
   - `configs/udev/90-tb350fu-keyboard.hwdb` → `/etc/udev/hwdb.d/90-tb350fu-keyboard.hwdb`
   - `configs/udev/90-tb350fu-charger.rules` → `/etc/udev/rules.d/90-tb350fu-charger.rules`
   - `configs/environment` → `/etc/environment`

*(Optional: Once verified on SD card, the rootfs can be migrated to the internal 108 GiB UFS `userdata` partition `/dev/sdc61` after confirming with the user and updating the rootfs UUID/label in `scripts/initramfs-init`.)*

---

### Phase 4 — Flash `boot_a` and First Boot

1. Confirm the tablet's bootloader is unlocked and the user has a verified backup of stock `boot.img`.
2. Boot the tablet into Fastboot mode (hold **Volume Down + Power**, or `adb reboot bootloader`).
3. Flash **only** `boot_a`:
   ```bash
   fastboot flash boot_a out/boot.img
   fastboot reboot
   ```
4. Wait ~15–20 seconds. The tablet brings up a **USB NCM Ethernet** gadget on `10.15.19.82`. Connect from the host via SSH (`ssh root@10.15.19.82`).

---

### Phase 5 — Post-Boot Hardware Verification Checklist

Run these checks over SSH (`root@10.15.19.82`) and confirm each passes:

```bash
# 1. Kernel & CPU
uname -a

# 2. Hardware Mali-G57 GPU (Panfrost)
dmesg | grep -i panfrost
ls -la /dev/dri/

# 3. Touchscreen (Himax HX83102J)
dmesg | grep -i himax
grep -i himax /proc/bus/input/devices

# 4. Quad Speaker Audio (4x AW88394 -> chip id = 2049, start success)
dmesg | grep -i aw88395
aplay -l

# 5. Battery & Charger (mm8013 + bq25890)
cat /sys/class/power_supply/mm8013/{capacity,status,voltage_now}
cat /sys/class/power_supply/bq25890-charger-0/{status,input_current_limit}

# 6. Wi-Fi & Bluetooth
ip a show wlan0
hciconfig -a
```

---

### Phase 6 — Desktop (`labwc` Wayland + `waybar`), Swap, and Optional Gaming

1. **Install Wayland desktop & utilities on the tablet:**
   ```bash
   apt-get update
   apt-get install -y --no-install-recommends \
     lightdm xfce4-session xfce4-settings xfce4-terminal xfce4-appfinder \
     thunar labwc xwayland waybar swaybg wlr-randr wtype grim \
     arc-theme papirus-icon-theme breeze-cursor-theme fonts-noto-core fonts-font-awesome \
     mesa-utils libgl1-mesa-dri mesa-vulkan-drivers \
     pipewire pipewire-alsa pipewire-pulse wireplumber alsa-ucm-conf \
     chromium gnome-text-editor papers vlc
   ```
2. **Deploy desktop configs from this repo:**
   - `configs/labwc/*` → `/home/<user>/.config/xfce4/labwc/` (and `/home/<user>/.config/labwc/`)
   - `configs/waybar/*` → `/home/<user>/.config/waybar/`
   - `scripts/tb350fu-chrome` → `/usr/local/bin/tb350fu-chrome` (`chmod +x`)
   - *(Optional)* `configs/chromium-newtab/` → `/home/<user>/.local/share/tb350fu-newtab/` and symlink into `/usr/share/chromium/extensions/tb350fu-newtab` (copy your wallpaper as `bg.png` inside that folder).
   - Enable `xfce-wayland` autologin in `/etc/lightdm/lightdm.conf.d/50-tb350fu.conf`.
   - Rebuild udev hwdb: `systemd-hwdb update && udevadm trigger`.
3. **Add an 8 GiB persistent swapfile** (strongly recommended for Chromium + IDE + Steam/Box64 on 6 GiB RAM):
   ```bash
   fallocate -l 8G /swapfile && chmod 600 /swapfile && mkswap /swapfile && swapon /swapfile
   echo '/swapfile none swap sw 0 0' >> /etc/fstab
   echo 'vm.swappiness=30' > /etc/sysctl.d/99-tb350fu-swap.conf
   ```
4. **Verify Mali-G57 hardware OpenGL inside Wayland/XWayland:**
   ```bash
   DISPLAY=:0 glxinfo -B | grep -E "OpenGL renderer|OpenGL version|direct"
   # Expected: direct rendering: Yes / OpenGL renderer string: Mali-G57 (Panfrost)
   ```
5. **(Optional) Steam + Box64 (`Box32`) Gaming:**
   - Install `box64` (`0.4.5+` with `Box32` + Dynarec) from `ryanfortner.github.io/box64-debs`.
   - Install native ARM64 wrapper libs (`libxss1`, `libsdl2-2.0-0`, `libsdl3-0`, `xz-utils`, `bzip2`, `unzip`, `zenity`, `xterm`, `binutils`).
   - Unpack Steam into `~/steam/` and install `scripts/steam-box64-wrapper` as `/usr/local/bin/steam`.
   - For classic DX8/DX9 Proton titles (e.g. *Rome: Total War Gold*), use `MESA_GL_VERSION_OVERRIDE=3.3 MESA_GLSL_VERSION_OVERRIDE=330 WINEDLLOVERRIDES=winegstreamer=d %command% -nm` so WineD3D uses Panfrost OpenGL cleanly without GStreamer WMV crashes.

---

## 4. Known Hardware & Software Gotchas (Troubleshooting Reference)

| Symptom | Root Cause | Verified Fix |
| --- | --- | --- |
| `aw88395 check sysst fail reg_val=0x0011 check:0x311` | Lenovo's `aw88395_acf.bin` DSP requires 64 BCLK/frame (`S32LE` @ 48 kHz), not `S16_LE` | Install `audio/wireplumber/50-tb350fu-alsa.conf` (`audio.format = "S32LE"`, `audio.rate = 48000`) |
| `I2S1: codec dai not found` on boot | `snd-soc-aw88395` lacks `of_match_table` | Autoload `snd-soc-aw88395` via `/etc/modules-load.d/tb350fu.conf` |
| AW88394 stuck in reset | `aw88395_hw_reset()` drives `0 -> 1` and leaves logical `1` while hardware RSTN is active-LOW | DTS **must** use `GPIO_ACTIVE_HIGH` on all 4 amp reset GPIOs |
| `mt6789-pinctrl: Invalid pull argument` | MT6789 PUPD pins reject bare `bias-pull-up` / `bias-pull-down` | Omit bare `bias-pull-up` / `bias-pull-down` on those pinctrl nodes |
| Desktop ghosting / cursor trails on `simpledrm` + `panfrost` | Panfrost Transaction Elimination (CRC) + DRM modifiers on static `simpledrm` buffers | Set `PAN_MESA_DEBUG=nocrc`, `WLR_DRM_NO_MODIFIERS=1`, `WLR_NO_HARDWARE_CURSORS=1` in `/etc/environment`; do **not** set `WLR_DRM_NO_ATOMIC=1` (breaks `wlr-randr --transform 270`) |
| Tablet discharges while plugged into PC USB | `bq25890` caps PC SDP ports at `500 mA` | Install `configs/udev/90-tb350fu-charger.rules` (`input_current_limit=2000000`, hardware VINDPM protects the port) |
| Pogo keyboard `Esc` / `Globe` / `Maximize` keys dead | Lenovo sends Android Consumer scancodes (`0xc0224`, `0xc0390`, `0xc0394`) | Install `configs/udev/90-tb350fu-keyboard.hwdb` and run `systemd-hwdb update && udevadm trigger` |
| GTK apps / panels hang ~40 s on startup | Missing AT-SPI accessibility bus timeout | Set `NO_AT_BRIDGE=1` in `/etc/environment` |
| Steam fails to open window or OOMs | Missing native `libsdl2`/`libsdl3`/`libxss1` + CEF GPU crash + 0 swap | Install those 3 ARM64 libs, use `scripts/steam-box64-wrapper`, and enable an 8 GiB swapfile |
| `poweroff` / Shutdown reboots instead of cutting power | `psci` registers poweroff at `SYS_OFF_PRIO_FIRMWARE + 2` (`258`), overriding `mt6323-poweroff`, and MT6358 uses `RTC_BBPU=0x588` + `RTC_WRTGR_MT6358=0x3a` | Enable `CONFIG_POWER_RESET_MT6323=y`, copy `drivers/power-mt6323-poweroff.c` + `drivers/mfd-mt6397-core.c` (`SYS_OFF_PRIO_FIRMWARE + 10` = `266` > `psci`) |
| Low-battery (2–3%) bootloop on USB | Boot current spike pulls voltage below PMIC cutoff before `bq25890` leaves 500 mA SDP | Install `configs/systemd/tb350fu-lowbat.{service,timer}` (clean 5% shutdown) and `tb350fu-charger-mode.service` (dims backlight + raises charger to 2 A in `androidboot.mode=charger`) |
