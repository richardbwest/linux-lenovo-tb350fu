// SPDX-License-Identifier: GPL-2.0
/*
 * Himax HX83102J SPI Zero-Flash Touchscreen Driver (Mainline Linux)
 * For Lenovo Tab P11 (2nd Gen) TB350FU (and other HX83102J SPI TDDI panels)
 */

#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/gpio/consumer.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/input/touchscreen.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/spi/spi.h>
#include <linux/unaligned.h>

#define HX_MAX_FINGERS		10
#define HX_COORD_INFO_SZ	56
#define HX_COORD_STYLUS_SZ	68
#define HX_SPI_CHUNK_SZ		256

#define HX_SPI_WRITE_PREFIX	0xF2
#define HX_SPI_READ_PREFIX	0xF3

/* Direct SPI registers */
#define HX_REG_AHB_ADDR_0	0x00
#define HX_REG_AHB_RDATA_0	0x08
#define HX_REG_AHB_DIR		0x0C
#define HX_REG_INCR4		0x0D
#define HX_REG_CONTI		0x13
#define HX_REG_EVENT_STACK	0x30
#define HX_REG_PSW_LB		0x31
#define HX_REG_PSW_UB		0x32

/* AHB 32-bit registers */
#define HX_AHB_TCON_RST		0x80020020
#define HX_AHB_RELOAD_STATUS	0x80050000
#define HX_AHB_RELOAD_CRC32	0x80050018
#define HX_AHB_RELOAD_FROM	0x80050020
#define HX_AHB_RELOAD_BEAT	0x80050028

#define HX_AHB_SYS_RESET	0x90000018
#define HX_AHB_RELOAD_ACTIVE	0x90000048
#define HX_AHB_CTRL_FW		0x9000005C
#define HX_AHB_CENTRAL_STATE	0x900000A8
#define HX_AHB_ICID		0x900000D0
#define HX_AHB_FLAG_RST_EVT	0x900000E4
#define HX_AHB_FW_STATE		0x900000F8

#define HX_AHB_FW_VER		0x10007004
#define HX_AHB_RAW_OUT_SEL	0x100072EC
#define HX_AHB_RELOAD_DIS	0x10007F00
#define HX_AHB_SORTING_MODE	0x10007F04
#define HX_AHB_FW_DBG_MSG	0x10007F40

struct hx83102j_ts {
	struct spi_device *spi;
	struct input_dev *input;
	struct gpio_desc *irq_gpio;
	struct touchscreen_properties prop;
	struct mutex lock;
	const char *fw_name;
	u8 *tx_buf;
	u8 *rx_buf;
};

static int debug_pkts = 0;
module_param(debug_pkts, int, 0644);

static int hx_bus_read(struct hx83102j_ts *ts, u8 reg, u8 *dst, size_t len)
{
	struct spi_transfer xfer = {};
	struct spi_message msg;
	int ret;

	if (len > HX_SPI_CHUNK_SZ)
		return -EINVAL;

	memset(ts->tx_buf, 0, len + 3);
	ts->tx_buf[0] = HX_SPI_READ_PREFIX;
	ts->tx_buf[1] = reg;
	ts->tx_buf[2] = 0x00;

	xfer.tx_buf = ts->tx_buf;
	xfer.rx_buf = ts->rx_buf;
	xfer.len = len + 3;

	spi_message_init(&msg);
	spi_message_add_tail(&xfer, &msg);

	ret = spi_sync(ts->spi, &msg);
	if (ret == 0)
		memcpy(dst, ts->rx_buf + 3, len);
	return ret;
}

static int hx_bus_write(struct hx83102j_ts *ts, u8 reg, const u8 *src, size_t len)
{
	struct spi_transfer xfer = {};
	struct spi_message msg;

	if (len > HX_SPI_CHUNK_SZ + 4)
		return -EINVAL;

	ts->tx_buf[0] = HX_SPI_WRITE_PREFIX;
	ts->tx_buf[1] = reg;
	if (len && src)
		memcpy(ts->tx_buf + 2, src, len);

	xfer.tx_buf = ts->tx_buf;
	xfer.len = len + 2;

	spi_message_init(&msg);
	spi_message_add_tail(&xfer, &msg);
	return spi_sync(ts->spi, &msg);
}

static int hx_burst_enable(struct hx83102j_ts *ts, bool auto_inc)
{
	u8 v;
	int ret;

	v = 0x31;
	ret = hx_bus_write(ts, HX_REG_CONTI, &v, 1);
	if (ret)
		return ret;

	v = auto_inc ? 0x11 : 0x10;
	return hx_bus_write(ts, HX_REG_INCR4, &v, 1);
}

static int hx_ahb_read(struct hx83102j_ts *ts, u32 addr, u8 *dst, size_t len)
{
	u8 abuf[4], dir = 0x00;
	int ret;

	ret = hx_burst_enable(ts, len > 4);
	if (ret)
		return ret;

	put_unaligned_le32(addr, abuf);
	ret = hx_bus_write(ts, HX_REG_AHB_ADDR_0, abuf, 4);
	if (ret)
		return ret;

	ret = hx_bus_write(ts, HX_REG_AHB_DIR, &dir, 1);
	if (ret)
		return ret;

	return hx_bus_read(ts, HX_REG_AHB_RDATA_0, dst, len);
}

static int hx_ahb_read_u32(struct hx83102j_ts *ts, u32 addr, u32 *val)
{
	u8 buf[4];
	int ret = hx_ahb_read(ts, addr, buf, 4);

	if (!ret)
		*val = get_unaligned_le32(buf);
	return ret;
}

static int hx_ahb_write(struct hx83102j_ts *ts, u32 addr, const u8 *src, size_t len)
{
	u8 *chunk_buf;
	size_t pos = 0;
	int ret = 0;

	chunk_buf = kmalloc(HX_SPI_CHUNK_SZ + 4, GFP_KERNEL);
	if (!chunk_buf)
		return -ENOMEM;

	while (pos < len) {
		size_t chunk = min_t(size_t, len - pos, HX_SPI_CHUNK_SZ);

		ret = hx_burst_enable(ts, chunk > 4);
		if (ret)
			break;

		put_unaligned_le32(addr + pos, chunk_buf);
		memcpy(chunk_buf + 4, src + pos, chunk);
		ret = hx_bus_write(ts, HX_REG_AHB_ADDR_0, chunk_buf, chunk + 4);
		if (ret)
			break;

		pos += chunk;
	}

	kfree(chunk_buf);
	return ret;
}

static int hx_ahb_write_u32(struct hx83102j_ts *ts, u32 addr, u32 val)
{
	u8 buf[4];

	put_unaligned_le32(val, buf);
	return hx_ahb_write(ts, addr, buf, 4);
}

static u32 hx_sw_crc32(const u8 *buf, u32 len)
{
	const u32 poly = 0x82F63B78;
	u32 crc = 0xFFFFFFFF;
	u32 i;
	int b;

	for (i = 0; i < len; i += 4) {
		crc ^= get_unaligned_le32(buf + i);
		for (b = 0; b < 32; b++) {
			if (crc & 1)
				crc = (crc >> 1) ^ poly;
			else
				crc >>= 1;
		}
	}
	return crc;
}

static u32 hx_check_hw_crc(struct hx83102j_ts *ts, u32 start_addr, u32 len)
{
	u32 val = 0;
	int i;

	hx_ahb_write_u32(ts, HX_AHB_RELOAD_FROM, start_addr);
	hx_ahb_write_u32(ts, HX_AHB_RELOAD_BEAT, 0x00990000 | ((len / 4) & 0xFFFF));

	for (i = 0; i < 100; i++) {
		if (hx_ahb_read_u32(ts, HX_AHB_RELOAD_STATUS, &val) == 0 &&
		    !(val & 0x01)) {
			hx_ahb_read_u32(ts, HX_AHB_RELOAD_CRC32, &val);
			return val;
		}
		usleep_range(5000, 6000);
	}
	return 0xFFFFFFFF;
}

static int hx_sense_off(struct hx83102j_ts *ts)
{
	u8 psw_lb = 0x27, psw_ub = 0x95;
	u32 state = 0;
	int i, ret;

	hx_ahb_write_u32(ts, HX_AHB_CTRL_FW, 0x000000A5);
	msleep(20);

	for (i = 0; i < 20; i++) {
		ret = hx_bus_write(ts, HX_REG_PSW_LB, &psw_lb, 1);
		if (ret)
			return ret;
		ret = hx_bus_write(ts, HX_REG_PSW_UB, &psw_ub, 1);
		if (ret)
			return ret;

		usleep_range(10000, 11000);
		ret = hx_ahb_read_u32(ts, HX_AHB_CENTRAL_STATE, &state);
		if (!ret && (state & 0xFF) == 0x0C) {
			dev_info(&ts->spi->dev, "entered safe mode (state=0x%08x)\n", state);
			/* Stock hx83102j_sense_off TCON reset */
			hx_ahb_write_u32(ts, HX_AHB_TCON_RST, 0x00000000);
			usleep_range(1000, 1500);
			return 0;
		}
		if (i == 9) {
			hx_ahb_write_u32(ts, HX_AHB_SYS_RESET, 0x00000055);
			msleep(20);
		}
	}

	dev_warn(&ts->spi->dev, "safe mode state=0x%08x (proceeding anyway)\n", state);
	hx_ahb_write_u32(ts, HX_AHB_TCON_RST, 0x00000000);
	usleep_range(1000, 1500);
	return 0;
}

static void hx_reload_to_active(struct hx83102j_ts *ts)
{
	u32 val = 0;
	int i;

	for (i = 0; i < 10; i++) {
		hx_ahb_write_u32(ts, HX_AHB_RELOAD_ACTIVE, 0x000000EC);
		usleep_range(2000, 2500);
		if (hx_ahb_read_u32(ts, HX_AHB_RELOAD_ACTIVE, &val) == 0 &&
		    (val & 0xFFFF) == 0x01EC) {
			dev_info(&ts->spi->dev, "reload_to_active OK (0x%08x)\n", val);
			return;
		}
	}
	dev_warn(&ts->spi->dev, "reload_to_active val=0x%08x\n", val);
}

static int hx_sense_on(struct hx83102j_ts *ts)
{
	u8 zero = 0x00;
	u32 central = 0, st = 0, f00 = 0, f04 = 0, fwv = 0;

	/* Power-on init registers (stock himax_mcu_power_on_init) */
	hx_ahb_write_u32(ts, HX_AHB_RAW_OUT_SEL, 0x00000000);
	hx_ahb_write_u32(ts, HX_AHB_SORTING_MODE, 0x00000000);
	hx_ahb_write_u32(ts, HX_AHB_RELOAD_DIS, 0x00009AA9);

	/* Stock hx83102j_sense_on(FlashMode=1): clear ctrl_fw, sleep 10ms, clear psw, reload_to_active */
	hx_ahb_write_u32(ts, HX_AHB_CTRL_FW, 0x00000000);
	usleep_range(10000, 11000);

	hx_bus_write(ts, HX_REG_PSW_LB, &zero, 1);
	hx_bus_write(ts, HX_REG_PSW_UB, &zero, 1);
	hx_reload_to_active(ts);

	msleep(150);

	hx_ahb_read_u32(ts, HX_AHB_CENTRAL_STATE, &central);
	hx_ahb_read_u32(ts, HX_AHB_FW_STATE, &st);
	hx_ahb_read_u32(ts, HX_AHB_RELOAD_DIS, &f00);
	hx_ahb_read_u32(ts, HX_AHB_SORTING_MODE, &f04);
	hx_ahb_read_u32(ts, HX_AHB_FW_VER, &fwv);
	dev_info(&ts->spi->dev,
		 "sense_on: central=0x%08x fw_state=0x%08x f00=0x%08x f04=0x%08x fwv=0x%08x\n",
		 central, st, f00, f04, fwv);
	return 0;
}

static int hx_load_zf_firmware(struct hx83102j_ts *ts)
{
	const struct firmware *fw = NULL;
	u32 zf_off = 0, dmin = 0xFFFFFFFF, dmax = 0, max_sz = 0, cfg_sz;
	u32 sram0, size0, fwa0, crc0, swc, hwc;
	u8 *cfg_buf = NULL;
	u8 part_num;
	int i, retry, ret;

	ret = request_firmware(&fw, ts->fw_name, &ts->spi->dev);
	if (ret) {
		dev_err(&ts->spi->dev, "failed to load firmware %s: %d\n", ts->fw_name, ret);
		return ret;
	}

	if (fw->size < 0x30000) {
		dev_err(&ts->spi->dev, "firmware too small: %zu\n", fw->size);
		release_firmware(fw);
		return -EINVAL;
	}

	/* Locate 0x00000a00 entry in 1K map header at offset 0x0000 */
	for (i = 0; i < 0x400; i += 16) {
		u32 code = get_unaligned_le32(fw->data + i);
		u32 off = get_unaligned_le32(fw->data + i + 4);

		if (code == 0x00000a00) {
			zf_off = off;
			break;
		}
	}

	if (!zf_off || zf_off + 256 > fw->size) {
		dev_err(&ts->spi->dev, "ZF partition table not found in %s\n", ts->fw_name);
		release_firmware(fw);
		return -EINVAL;
	}

	part_num = fw->data[zf_off + 12];
	if (part_num <= 1 || part_num > 32) {
		dev_err(&ts->spi->dev, "invalid ZF part_num=%u at 0x%x\n", part_num, zf_off);
		release_firmware(fw);
		return -EINVAL;
	}

	dev_info(&ts->spi->dev, "loading %s (%zu bytes, %u ZF SRAM parts from 0x%x)...\n",
		 ts->fw_name, fw->size, part_num, zf_off);

	hx_ahb_write_u32(ts, HX_AHB_RELOAD_DIS, 0x00009AA9);

	/* Part 0: ISRAM */
	sram0 = get_unaligned_le32(fw->data + zf_off);
	size0 = get_unaligned_le32(fw->data + zf_off + 4);
	fwa0  = get_unaligned_le32(fw->data + zf_off + 8);
	if (fwa0 + size0 > fw->size) {
		ret = -EINVAL;
		goto out_release;
	}

	for (retry = 0; retry < 3; retry++) {
		ret = hx_ahb_write(ts, sram0, fw->data + fwa0, size0);
		if (ret)
			goto out_release;
		crc0 = hx_check_hw_crc(ts, sram0, size0);
		if (crc0 == 0)
			break;
		dev_warn(&ts->spi->dev, "ISRAM HW CRC=0x%08x (retry %d)\n", crc0, retry);
	}
	dev_info(&ts->spi->dev, "ISRAM HW CRC=0x%08x (%s)\n", crc0, crc0 == 0 ? "PASS" : "FAIL");
	if (crc0 != 0) {
		ret = -EIO;
		goto out_release;
	}

	/* Parts 1..N-1: merge into one zero-filled DSRAM buffer (exact stock himax_zf_part_info) */
	for (i = 1; i < part_num; i++) {
		const u8 *ent = fw->data + zf_off + i * 16;
		u32 sa = get_unaligned_le32(ent) & ~3U;
		u32 sz = get_unaligned_le32(ent + 4);

		if (sa < dmin)
			dmin = sa;
		if (sa > dmax) {
			dmax = sa;
			max_sz = sz;
		}
	}

	cfg_sz = (dmax - dmin) + max_sz;
	if (cfg_sz % 16)
		cfg_sz += 16 - (cfg_sz % 16);

	if (cfg_sz == 0 || cfg_sz > 0x20000) {
		dev_err(&ts->spi->dev, "unexpected DSRAM cfg_sz=0x%x\n", cfg_sz);
		ret = -EINVAL;
		goto out_release;
	}

	cfg_buf = kzalloc(cfg_sz, GFP_KERNEL);
	if (!cfg_buf) {
		ret = -ENOMEM;
		goto out_release;
	}

	for (i = 1; i < part_num; i++) {
		const u8 *ent = fw->data + zf_off + i * 16;
		u32 sa = get_unaligned_le32(ent) & ~3U;
		u32 sz = get_unaligned_le32(ent + 4);
		u32 fa = get_unaligned_le32(ent + 8);

		if (fa + sz > fw->size || (sa - dmin) + sz > cfg_sz) {
			ret = -EINVAL;
			goto out_free;
		}
		memcpy(cfg_buf + (sa - dmin), fw->data + fa, sz);
	}

	swc = hx_sw_crc32(cfg_buf, cfg_sz);
	for (retry = 0; retry < 3; retry++) {
		ret = hx_ahb_write(ts, dmin, cfg_buf, cfg_sz);
		if (ret)
			goto out_free;
		hwc = hx_check_hw_crc(ts, dmin, cfg_sz);
		if (hwc == swc)
			break;
		dev_warn(&ts->spi->dev, "DSRAM CRC mismatch sw=0x%08x hw=0x%08x (retry %d)\n",
			 swc, hwc, retry);
	}
	dev_info(&ts->spi->dev, "DSRAM base=0x%08x sz=%u SW=0x%08x HW=0x%08x (%s)\n",
		 dmin, cfg_sz, swc, hwc, swc == hwc ? "PASS" : "FAIL");
	if (hwc != swc)
		ret = -EIO;

out_free:
	kfree(cfg_buf);
out_release:
	release_firmware(fw);
	return ret;
}

static bool hx_checksum_ok(const u8 *buf, size_t len)
{
	u32 sum = 0;
	bool all_zero = true;
	size_t i;

	for (i = 0; i < len; i++) {
		sum += buf[i];
		if (buf[i] != 0)
			all_zero = false;
	}
	return !all_zero && ((sum & 0xFF) == 0);
}

static irqreturn_t hx_irq_handler(int irq, void *dev_id)
{
	struct hx83102j_ts *ts = dev_id;
	u8 buf[HX_COORD_STYLUS_SZ];
	int i, ret;
	bool valid;

	/* Exact stock hx83102j_read_event_stack: direct SPI bus_read(0x30) only! */
	mutex_lock(&ts->lock);
	ret = hx_bus_read(ts, HX_REG_EVENT_STACK, buf, sizeof(buf));
	mutex_unlock(&ts->lock);
	if (ret)
		return IRQ_HANDLED;

	if (debug_pkts > 0) {
		debug_pkts--;
		print_hex_dump(KERN_INFO, "hx83102j pkt: ", DUMP_PREFIX_OFFSET,
			       16, 1, buf, sizeof(buf), false);
	}

	valid = hx_checksum_ok(buf, HX_COORD_STYLUS_SZ) ||
		hx_checksum_ok(buf, HX_COORD_INFO_SZ);
	if (!valid)
		return IRQ_HANDLED;

	for (i = 0; i < HX_MAX_FINGERS; i++) {
		u16 x = get_unaligned_be16(buf + i * 4);
		u16 y = get_unaligned_be16(buf + i * 4 + 2);
		u8 w = buf[40 + i];
		bool down = (x != 0xFFFF && y != 0xFFFF &&
			     x <= ts->prop.max_x && y <= ts->prop.max_y);

		input_mt_slot(ts->input, i);
		input_mt_report_slot_state(ts->input, MT_TOOL_FINGER, down);
		if (down) {
			touchscreen_report_pos(ts->input, &ts->prop, x, y, true);
			input_report_abs(ts->input, ABS_MT_TOUCH_MAJOR, w ? w : 10);
		}
	}

	input_mt_sync_frame(ts->input);
	input_sync(ts->input);
	return IRQ_HANDLED;
}

static int hx83102j_probe(struct spi_device *spi)
{
	struct hx83102j_ts *ts;
	u32 icid = 0;
	int irq, ret;

	ts = devm_kzalloc(&spi->dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;

	ts->spi = spi;
	mutex_init(&ts->lock);
	spi_set_drvdata(spi, ts);

	ts->tx_buf = devm_kzalloc(&spi->dev, HX_SPI_CHUNK_SZ + 16, GFP_KERNEL);
	ts->rx_buf = devm_kzalloc(&spi->dev, HX_SPI_CHUNK_SZ + 16, GFP_KERNEL);
	if (!ts->tx_buf || !ts->rx_buf)
		return -ENOMEM;

	if (device_property_read_string(&spi->dev, "firmware-name", &ts->fw_name))
		ts->fw_name = "Himax_firmware_boe.bin";

	ts->irq_gpio = devm_gpiod_get_optional(&spi->dev, "irq", GPIOD_IN);
	if (IS_ERR(ts->irq_gpio))
		return PTR_ERR(ts->irq_gpio);

	spi->bits_per_word = 8;
	spi->mode = SPI_MODE_3;
	spi->max_speed_hz = 4000000;
	ret = spi_setup(spi);
	if (ret)
		return ret;

	ret = hx_sense_off(ts);
	if (ret)
		return ret;

	ret = hx_ahb_read_u32(ts, HX_AHB_ICID, &icid);
	if (ret) {
		dev_err(&spi->dev, "failed to read ICID over SPI: %d\n", ret);
		return ret;
	}
	dev_info(&spi->dev, "Himax SPI ICID=0x%08x\n", icid);

	if ((icid & 0xFFFF0000) == 0x00000000 || icid == 0xFFFFFFFF) {
		dev_err(&spi->dev, "invalid ICID 0x%08x\n", icid);
		return -ENODEV;
	}

	ret = hx_load_zf_firmware(ts);
	if (ret)
		return ret;

	ret = hx_sense_on(ts);
	if (ret)
		return ret;

	ts->input = devm_input_allocate_device(&spi->dev);
	if (!ts->input)
		return -ENOMEM;

	ts->input->name = "Himax HX83102J Touchscreen";
	ts->input->id.bustype = BUS_SPI;
	ts->input->dev.parent = &spi->dev;

	input_set_abs_params(ts->input, ABS_MT_POSITION_X, 0, 1200, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_POSITION_Y, 0, 2000, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);
	touchscreen_parse_properties(ts->input, true, &ts->prop);

	ret = input_mt_init_slots(ts->input, HX_MAX_FINGERS,
				  INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (ret)
		return ret;

	ret = input_register_device(ts->input);
	if (ret)
		return ret;

	irq = spi->irq;
	if (irq <= 0 && ts->irq_gpio)
		irq = gpiod_to_irq(ts->irq_gpio);
	if (irq <= 0)
		irq = irq_of_parse_and_map(spi->dev.of_node, 0);
	if (irq <= 0) {
		dev_err(&spi->dev, "no IRQ found: %d\n", irq);
		return irq ? irq : -EINVAL;
	}

	ret = devm_request_threaded_irq(&spi->dev, irq, NULL,
					hx_irq_handler,
					IRQF_TRIGGER_FALLING | IRQF_ONESHOT,
					"hx83102j-ts", ts);
	if (ret) {
		dev_err(&spi->dev, "failed to request IRQ %d: %d\n", irq, ret);
		return ret;
	}

	dev_info(&spi->dev, "Himax HX83102J touchscreen ready (%ux%u, irq=%d, gpio=%d)\n",
		 ts->prop.max_x, ts->prop.max_y, irq,
		 ts->irq_gpio ? gpiod_get_value_cansleep(ts->irq_gpio) : -1);
	return 0;
}

static const struct of_device_id hx83102j_of_match[] = {
	{ .compatible = "himax,hx83102j" },
	{ }
};
MODULE_DEVICE_TABLE(of, hx83102j_of_match);

static const struct spi_device_id hx83102j_spi_id[] = {
	{ "hx83102j", 0 },
	{ }
};
MODULE_DEVICE_TABLE(spi, hx83102j_spi_id);

static struct spi_driver hx83102j_driver = {
	.driver = {
		.name = "himax_hx83102j_spi",
		.of_match_table = hx83102j_of_match,
	},
	.id_table = hx83102j_spi_id,
	.probe = hx83102j_probe,
};
module_spi_driver(hx83102j_driver);

MODULE_DESCRIPTION("Himax HX83102J SPI Zero-Flash Touchscreen Driver");
MODULE_LICENSE("GPL");
