# Mainline Linux for Lenovo Tab P11 (2nd Gen, `TB350FU`)

Native mainline **Linux 7.3.3** + **Debian 13 (Trixie) ARM64** port for the **Lenovo Tab P11 (2nd Gen), Wi-Fi model (`TB350FU`)** powered by the MediaTek **MT8781 / MT6789 (Helio G99)** SoC.

> [!WARNING]
> **Flashing your device carries risk.** Always take a full backup of your stock partitions (especially `boot_a`, `preloader`, `lk_a`, `vendor_boot_a`, `dtbo_a`, `vbmeta_a`, `nvram`, `proinfo`, `seccfg`) before making any changes. Only `boot_a` (and the `userdata` / Linux rootfs partition) needs to be touched — never overwrite bootloader or calibration partitions.

---

## Screenshots

| Wayland Desktop (`labwc` + `waybar` bottom dock) | Mainline Linux 7.3.3 & Mali-G57 (`panfrost`) Readout |
| --- | --- |
| ![Desktop](screenshots/desktop.jpg) | ![System Info](screenshots/sysinfo.jpg) |

---

## Hardware Status (`TB350FU` / MT8781 / 6 GiB RAM / 128 GiB UFS)

| Subsystem | Component / Driver | Status | Notes |
| --- | --- | --- | --- |
| **SoC & Boot** | MediaTek MT8781 / MT6789 (Helio G99), 8 cores | Working | Mainline Linux 7.3.3 booting from internal UFS (`/dev/sdc61`) |
| **Display** | 2000×1200 IPS (`simpledrm`, rotated `Transform: 270`) | Working | Smooth landscape output on Wayland (`labwc`) |
| **GPU (3D)** | Arm Mali-G57 MC2 (`panfrost`, Mesa 25.0) | Working | Hardware OpenGL 3.1 / OpenGL ES 3.1 (`direct rendering: Yes`) |
| **Touchscreen** | Himax HX83102J SPI Zero-Flash (`himax_hx83102j_spi.c`) | Working | Full multi-touch, tap, drag, double-tap (requires BOE firmware) |
| **Quad Speakers** | MT6789 AFE + MT6366 + 4× Awinic AW88394 (`snd-soc-aw88395`) | Working | All 4 SmartPAs active via ALSA UCM2 + WirePlumber (`S32LE` @ 48 kHz) |
| **Internal Mics** | MT6358/MT6366 AMIC (`mt6789-mt6366.c`) | Working | Integrated in UCM2 profile |
| **Backlight** | Kinetic KTZ8866 (`ktz8866`) | Working | Smooth hardware brightness control |
| **Battery & Charging** | MM8013 fuel gauge + TI BQ25890 charger | Working | 2 A input limit udev rule with hardware VINDPM protection |
| **Wi-Fi** | MediaTek MT7902 / MT7921S (`mt7921s`) | Working | Stable dual-band Wi-Fi |
| **Bluetooth** | MediaTek SDIO (`btmtksdio`) | Working | Audio & peripherals |
| **Pogo Keyboard** | Lenovo HID-over-I2C (`17EF:6160`) | Working | `udev hwdb` remaps Back → `Esc`, Globe → `Super_L`, Maximize → `F13` |
| **Pogo Touchpad** | ELAN HID-over-I2C (`04F3:31A8`) | Working | Tap-to-click, clickfinger, natural scroll, fast pointer speed |
| **USB Networking** | USB-C NCM Ethernet gadget | Working | Reliable SSH/SCP over USB (`10.15.19.82`) |
| **Cameras** | Front / Rear sensors | Untested | Not yet wired in DTS |

---

## Repository Structure

```text
.
├── dts/
│   └── mt8781-lenovo-tb350fu.dts      # Mainline Linux 7.3.3 Device Tree
├── drivers/
│   ├── input/
│   │   └── himax_hx83102j_spi.c       # Himax HX83102J SPI Zero-Flash touchscreen driver
│   └── sound/
│       └── mt6789-mt6366.c            # MT6789 + MT6366 + 4x AW88394 ASoC machine driver
├── audio/
│   ├── ucm2/Lenovo/TB350FU/           # ALSA UCM2 profile (TB350FU.conf, HiFi.conf)
│   ├── wireplumber/50-tb350fu-alsa.conf # Enforces S32LE @ 48 kHz + soft-mixer for AW88395 DSP
│   └── modules-load.d/tb350fu.conf    # Autoloads snd-soc-aw88395 on boot
├── scripts/
│   ├── build_kernel.sh                # Cross-compiles Linux 7.3.3 + packs Android boot.img
│   ├── build_sdcard_rootfs.sh         # Builds Debian 13 (Trixie) ARM64 rootfs
│   ├── initramfs-init                 # Minimal initramfs init script
│   ├── tb350fu-chrome                 # Opens new Chromium tab (or launches maximized) on Wayland
│   └── steam-box64-wrapper            # Steam launcher wrapper for Box64/Box32 + Panfrost WineD3D
└── configs/
    ├── environment                    # System env (PAN_MESA_DEBUG=nocrc, WLR_DRM_NO_MODIFIERS=1, NO_AT_BRIDGE=1)
    ├── udev/
    │   ├── 90-tb350fu-keyboard.hwdb   # Pogo keyboard scancode remaps (Esc, Globe, Maximize)
    │   └── 90-tb350fu-charger.rules   # Raises BQ25890 input_current_limit to 2000 mA
    ├── labwc/                         # Wayland compositor config (rotation, touch, touchpad, shortcuts, 42px buttons)
    ├── waybar/                        # Floating dark-glass back-layer bottom dock
    └── chromium-newtab/               # Minimal Manifest V3 New Tab extension (clock, DuckDuckGo, top sites)
```

---

## Key Porting Details & Gotchas

### 1. Himax HX83102J Touchscreen (`drivers/input/himax_hx83102j_spi.c`)
- The BOE panel on `TB350FU` uses SPI Zero-Flash firmware (`Himax_firmware_boe_2.bin`).
- Requires TCON reset (`0x80020020 = 0`), a merged zero-filled DSRAM upload (`0x10001538`, 45,856 B) matching HW/SW CRC, `IRQ_TYPE_EDGE_FALLING` on GPIO 54, and no bare `bias-pull-up` on MT6789 PUPD pinctrl pins.

### 2. Quad Speaker Audio (`AW88394` / `snd-soc-aw88395`)
- All 4 amplifiers (`5-0037`, `5-0036`, `6-0034`, `6-0035`) use `GPIO_ACTIVE_HIGH` in DTS because `aw88395_hw_reset()` drives `0 -> 1` and leaves logical `1` for active-LOW hardware `RSTN`.
- `snd-soc-aw88395` lacks an `of_match_table`, so it must be autoloaded via `/etc/modules-load.d/tb350fu.conf`.
- Lenovo's `aw88395_acf.bin` DSP firmware requires **64 BCLK/frame (`S32LE` @ 48 kHz)**; `S16_LE` fails `sysst` (`0x0011` instead of `0x0311`). `audio/wireplumber/50-tb350fu-alsa.conf` enforces `S32LE` @ 48 kHz cleanly.

### 3. Required Proprietary Firmware (Not Included)
Extract these from your tablet's stock Android `vendor` / `vendor_dlkm` partition and place them in `/lib/firmware/`:
- `/lib/firmware/Himax_firmware_boe_2.bin` *(touchscreen)*
- `/lib/firmware/aw88395_acf.bin` *(copied from stock `aw883xx_acf.bin` — quad speaker DSP)*
- `/lib/firmware/mediatek/WIFI_RAM_CODE_MT7902_1.bin` & `WIFI_MT7902_patch_mcu_1_1_hdr.bin` *(from `linux-firmware` / upstream MediaTek)*
- `/lib/firmware/mediatek/BT_RAM_CODE_MT7902_1_1_hdr.bin` & `bt_mt7902_1_1.cfg` *(Bluetooth)*

### 4. Desktop & Hardware GPU (`labwc` + `waybar` + `panfrost`)
- Running **XFCE 4.20 Wayland (`labwc`)** + **`waybar`** gives native hardware **Mali-G57 (Panfrost)** OpenGL 3.1 / OpenGL ES 3.1 on both Wayland and XWayland (`PAN_MESA_DEBUG=nocrc`, `WLR_DRM_NO_MODIFIERS=1`).
- `configs/waybar/` configures a floating dark-glass bottom dock on `"layer": "bottom"` (`"exclusive": false`) so maximized apps use the full `2000×1200` display and tapping the **Globe** key (`Super_L`) minimizes windows to reveal the dock.
- `configs/udev/90-tb350fu-keyboard.hwdb` remaps the Pogo keyboard's Android Back (`0xc0224`) → `Esc`, Globe (`0xc0390`) → `Super_L`, and Maximize (`0xc0394`) → `F13`.

### 5. Gaming (`box64` + `Box32` + Panfrost)
- Native ARM64 strategy games (`0ad`, `wesnoth`, `warzone2100`, `freeciv`, `openttd`, `widelands`, `triplea`, `freeorion`, `freecol`, `unciv`, `Open Doctrines`) run directly on Mali-G57 Panfrost.
- x86/x86_64 titles (**Steam**, **OpenRA**, classic **Rome: Total War Gold**) run via **`box64` 0.4.5+** (with `Box32` + Dynarec) + `PROTON_USE_WINED3D=1` and `MESA_GL_VERSION_OVERRIDE=3.3 MESA_GLSL_VERSION_OVERRIDE=330`. Adding an 8 GiB swapfile is strongly recommended for Steam/Proton.

---

## License

Kernel drivers (`himax_hx83102j_spi.c`, `mt6789-mt6366.c`) and Device Tree (`mt8781-lenovo-tb350fu.dts`) are licensed under **GPL-2.0** (matching the Linux kernel). Configs, scripts, and the Chromium New Tab extension are provided under **MIT**.
