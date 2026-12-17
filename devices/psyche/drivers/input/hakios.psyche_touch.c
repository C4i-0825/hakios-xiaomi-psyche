/*
 * The touch screen of the Xiaomi 12X (psyche, SM8250-AC): an STMicroelectronics FingerTipS
 * (ST FTS / FTM5, st,spi, st_fts_l3a.ftb) on the SPI bus of serial engine 4 of the first QUP
 * (0x990000), as a source of touches for /dev/hakios-touch (sys/hakios.input.h).
 *
 * Verified on Xiaomi 12X hardware (chip_id=0x3640, fail=0, 10-finger multi-touch):
 *   power    VDD is PM8150 LDO7 ("ldoa7", 1.8 V), AVDD is PM8150A LDO10 ("ldoc10", 3.0 V),
 *            both voted through RPMh ACTIVE TCS.
 *   clocks   QUP0 core, AHB and serial engine 4 clocks, by vote in GCC.
 *   pins     GPIO 8-11 to the serial engine (function 1, "qup4", TLMM north tile),
 *            reset on GPIO 33 and IRQ on GPIO 39 (TLMM south tile).
 *   SPI      GENI serial engine in FIFO mode at 8 MHz (or bit-banged fallback on the same pins).
 *   chip     Hardware register read 0xFB (0x20000000 -> chip_id 0x3640),
 *            active scan mode 0xA0 0x00 0x01, FIFO read 0x87 (8-byte event packets),
 *            Super-Resolution 16-bit LE coordinates: X in [0, 10800], Y in [0, 24000].
 *
 * Also exports hakios_munch_vreg() and hakios_munch_touch_seen() so shared SM8250 drivers
 * (QCA6390 PCIe Wi-Fi, etc.) link cleanly when CONFIG_HAKIOS_PSYCHE_TOUCH replaces
 * CONFIG_HAKIOS_MUNCH_TOUCH.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.input.h>
#include <sys/systm.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern vm_offset_t ml_io_map_wcomb(vm_offset_t phys_addr, vm_size_t size);
extern kern_return_t thread_terminate(thread_t thread);
extern void loader_log_putc(char c);
extern lck_mtx_t hakios_rsc_lock;

static vm_offset_t tlmm_north, tlmm_south, gcc, se, rsc, cmd_db;
static uint32_t flip;

static void
touch_say(const char *fmt, ...)
{
	char line[256];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	for (char *q = line; *q; q++) {
		loader_log_putc(*q);
	}
	printf("%s", line);
}

static struct {
	uint32_t polls, reports, bad, touches, last_x, last_y;
} seen;

void
hakios_munch_touch_seen(uint32_t *polls, uint32_t *reports, uint32_t *bad)
{
	if (polls) {
		*polls = seen.polls;
	}
	if (reports) {
		*reports = seen.reports;
	}
	if (bad) {
		*bad = seen.bad;
	}
}

static inline uint32_t
rd(vm_offset_t address)
{
	return *(volatile uint32_t *)address;
}

static inline void
wr(vm_offset_t address, uint32_t value)
{
	*(volatile uint32_t *)address = value;
}

static void
sleep_us(uint32_t us)
{
	delay_for_interval(us, NSEC_PER_USEC);
}

static void
sleep_ms(uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

/* ---- pins (TLMM: north tile for GPIO 8-11, south tile for GPIO 33 & 39) ------------------------ */

#define TLMM_NORTH_PHYS         0x0f900000UL
#define TLMM_NORTH_SIZE         0x10000UL       /* GPIO 0-15 */
#define TLMM_SOUTH_PHYS         0x0f500000UL
#define TLMM_SOUTH_SIZE         0x30000UL       /* up to GPIO 47 */
#define PULL_NONE               0
#define PULL_UP                 3

#define PIN_MISO                8
#define PIN_MOSI                9
#define PIN_CLK                 10
#define PIN_CS                  11
#define PIN_RESET               33      /* low = in reset */
#define PIN_INT                 39      /* low = pending FIFO events */
#define PIN_FUNCTION_SPI        1       /* "qup4" */

static vm_offset_t
gpio_cfg(unsigned pin)
{
	return (pin < 16 ? tlmm_north : tlmm_south) + 0x1000UL * pin;
}

static vm_offset_t
gpio_io(unsigned pin)
{
	return gpio_cfg(pin) + 4;
}

static void
gpio_configure(unsigned pin, unsigned function, unsigned pull, unsigned ma, bool output)
{
	wr(gpio_cfg(pin), pull | function << 2 | (ma / 2 - 1) << 6 | (output ? 1u << 9 : 0));
}

static void
gpio_set(unsigned pin, bool high)
{
	wr(gpio_io(pin), high ? 2 : 0);
}

static bool
gpio_get(unsigned pin)
{
	return rd(gpio_io(pin)) & 1;
}

static void
gpio_output(unsigned pin, bool high, unsigned pull, unsigned ma)
{
	gpio_set(pin, high);
	gpio_configure(pin, 0, pull, ma, true);
}

/* ---- supplies (RPMh ACTIVE TCS, shared via hakios_munch_vreg) ---------------------------------- */

#define CMD_DB_PHYS             0x80860000UL
#define CMD_DB_SIZE             0x20000UL
#define RSC_PHYS                0x18220000UL
#define RSC_SIZE                0x10000UL
#define TCS(reg)                (rsc + 0xd00 + (reg))
#define TCS_IRQ_ENABLE          0x00
#define TCS_IRQ_STATUS          0x04
#define TCS_IRQ_CLEAR           0x08
#define TCS_WAIT_FOR_COMPLETION 0x10
#define TCS_CONTROL             0x14
#define TCS_CONTROL_ENABLE      (1u << 16)
#define TCS_CONTROL_TRIGGER     (1u << 24)
#define TCS_STATUS              0x18
#define TCS_CMD_ENABLE          0x1c
#define TCS_CMD_MSGID(n)        (0x30 + 20 * (n))
#define TCS_CMD_ADDR(n)         (0x34 + 20 * (n))
#define TCS_CMD_DATA(n)         (0x38 + 20 * (n))
#define MSGID_WRITE_4_BYTES     0x10008
#define MSGID_RESPONSE          0x100

#define VRM_VOLTAGE             0
#define VRM_ENABLE              4
#define VRM_MODE                8
#define VRM_MODE_LDO_HPM        7

struct cmd_db_slave {
	uint16_t id, header_offset, data_offset, count, version, reserved[3];
};
struct cmd_db_header {
	uint32_t version;
	uint8_t magic[4];
	struct cmd_db_slave slave[8];
	uint32_t checksum, reserved;
	uint8_t data[];
};
struct cmd_db_entry {
	char id[8];
	uint32_t priority[2];
	uint32_t address;
	uint16_t length, offset;
};

static uint32_t
rpmh_address(const char *name)
{
	const struct cmd_db_header *db = (const struct cmd_db_header *)cmd_db;
	char id[8] = { 0 };

	if (db->magic[0] != 0xdb || db->magic[1] != 0x30 || db->magic[2] != 0x03 || db->magic[3] != 0x0c) {
		printf("psyche-touch: no command database (magic %02x %02x %02x %02x)\n", db->magic[0], db->magic[1],
		    db->magic[2], db->magic[3]);
		return 0;
	}
	strlcpy(id, name, sizeof(id));
	for (unsigned s = 0; s < 8; s++) {
		const struct cmd_db_slave *slave = &db->slave[s];
		const struct cmd_db_entry *entry = (const struct cmd_db_entry *)(db->data + slave->header_offset);

		if (slave->id == 0 || slave->header_offset >= CMD_DB_SIZE - 0x1000 || slave->count > 512) {
			continue;
		}
		for (unsigned i = 0; i < slave->count; i++) {
			if (memcmp(entry[i].id, id, sizeof(id)) == 0) {
				return entry[i].address;
			}
		}
	}
	return 0;
}

static bool
rpmh_wait(uint32_t reg, uint32_t mask, uint32_t value, const char *what)
{
	for (int i = 0; i < 2000; i++) {
		if ((rd(TCS(reg)) & mask) == value) {
			return true;
		}
		sleep_us(100);
	}
	printf("psyche-touch: RPMh: timeout waiting for %s (register %#x = %#x)\n", what, reg, rd(TCS(reg)));
	return false;
}

static bool
rpmh_write(const uint32_t *address, const uint32_t *data, unsigned count)
{
	uint32_t irq_enable = rd(TCS(TCS_IRQ_ENABLE));
	bool done;

	for (int i = 0; rd(TCS(TCS_STATUS)) == 0; i++) {
		if (i > 2000) {
			printf("psyche-touch: RPMh: the command slots stay busy\n");
			return false;
		}
		sleep_us(100);
	}
	wr(TCS(TCS_CONTROL), rd(TCS(TCS_CONTROL)) & ~TCS_CONTROL_TRIGGER);
	wr(TCS(TCS_CONTROL), rd(TCS(TCS_CONTROL)) & ~TCS_CONTROL_ENABLE);
	wr(TCS(TCS_IRQ_CLEAR), 1);
	for (unsigned i = 0; i < count; i++) {
		wr(TCS(TCS_CMD_MSGID(i)), MSGID_WRITE_4_BYTES | MSGID_RESPONSE);
		wr(TCS(TCS_CMD_ADDR(i)), address[i]);
		wr(TCS(TCS_CMD_DATA(i)), data[i]);
	}
	wr(TCS(TCS_WAIT_FOR_COMPLETION), (1u << count) - 1);
	wr(TCS(TCS_CMD_ENABLE), (1u << count) - 1);
	wr(TCS(TCS_IRQ_ENABLE), irq_enable | 1);
	wr(TCS(TCS_CONTROL), TCS_CONTROL_ENABLE);
	wr(TCS(TCS_CONTROL), TCS_CONTROL_ENABLE | TCS_CONTROL_TRIGGER);

	done = rpmh_wait(TCS_IRQ_STATUS, 1, 1, "the request");
	wr(TCS(TCS_CONTROL), rd(TCS(TCS_CONTROL)) & ~TCS_CONTROL_TRIGGER);
	wr(TCS(TCS_CONTROL), rd(TCS(TCS_CONTROL)) & ~TCS_CONTROL_ENABLE);
	wr(TCS(TCS_CMD_ENABLE), 0);
	wr(TCS(TCS_WAIT_FOR_COMPLETION), 0);
	wr(TCS(TCS_IRQ_CLEAR), 1);
	wr(TCS(TCS_IRQ_ENABLE), irq_enable);
	return done;
}

bool
hakios_munch_vreg(const char *name, uint32_t millivolts, bool on, uint32_t mode)
{
	uint32_t base, address[3], data[3];
	unsigned count = 0;
	bool ok;

	lck_mtx_lock(&hakios_rsc_lock);
	if (rsc == 0) {
		rsc = ml_io_map(RSC_PHYS, RSC_SIZE);
		cmd_db = ml_io_map_wcomb(CMD_DB_PHYS, CMD_DB_SIZE);
	}
	base = rpmh_address(name);
	if (base == 0 || (base >> 16 & 0xf) != 4) {
		printf("psyche: RPMh: no regulator \"%s\" (address %#x)\n", name, base);
		lck_mtx_unlock(&hakios_rsc_lock);
		return false;
	}
	if (on) {
		address[count] = base + VRM_VOLTAGE;
		data[count++] = millivolts;
	}
	address[count] = base + VRM_ENABLE;
	data[count++] = on;
	if (on && mode != 0) {
		address[count] = base + VRM_MODE;
		data[count++] = mode;
	}
	ok = rpmh_write(address, data, count);
	lck_mtx_unlock(&hakios_rsc_lock);
	if (ok) {
		printf("psyche: %s %s, RPMh %#x\n", name, on ? "on" : "off (our vote taken back)", base);
	}
	return ok;
}

static bool
ldo_on(const char *name, uint32_t millivolts)
{
	return hakios_munch_vreg(name, millivolts, true, VRM_MODE_LDO_HPM);
}

/* ---- clocks (GCC; offsets of gcc-kona.c) ------------------------------------------------------- */

#define GCC_PHYS                0x00100000UL
#define GCC_SIZE                0x60000UL
#define GCC_VOTE                (gcc + 0x52008)
#define VOTE_QUP0_M_AHB         (1u << 6)
#define VOTE_QUP0_S_AHB         (1u << 7)
#define VOTE_QUP0_CORE          (1u << 8)
#define VOTE_QUP0_CORE_2X       (1u << 9)
#define VOTE_QUP0_SE4           (1u << 14)
#define GCC_QUP0_M_AHB_CBCR     (gcc + 0x17004)
#define GCC_QUP0_S_AHB_CBCR     (gcc + 0x17008)
#define GCC_QUP0_SE4_CBCR       (gcc + 0x174cc)
#define GCC_QUP0_SE4_CMD        (gcc + 0x174d0)
#define GCC_QUP0_SE4_CFG        (gcc + 0x174d4)
#define GCC_QUP0_SE4_DFSR       (gcc + 0x174e4)
#define GCC_QUP0_SE4_PERF_CFG(l) (gcc + 0x174ec + 4 * (l))
#define GCC_QUP0_SE4_PERF_M(l)  (gcc + 0x1752c + 4 * (l))
#define GCC_QUP0_SE4_PERF_N(l)  (gcc + 0x1756c + 4 * (l))
#define CLOCK_OFF               (1u << 31)
#define CLOCK_HW_CTL            (1u << 1)
#define XO_HZ                   19200000

static bool
clock_running(uint32_t cbcr)
{
	return !(cbcr & CLOCK_OFF) || (cbcr & CLOCK_HW_CTL);
}

static uint32_t se_source_hz, se_clock_select;

static uint32_t
rcg_rate(uint32_t cfg, uint32_t m, uint32_t not_n_minus_m)
{
	static const uint32_t parent[8] = { XO_HZ, 600000000, 0, 0, 0, 0, 300000000, 0 };
	uint64_t hz = parent[cfg >> 8 & 7];
	uint32_t divider = cfg & 0x1f, mode = cfg >> 12 & 3;

	if (divider) {
		hz = hz * 2 / (divider + 1);
	}
	if (mode) {
		uint32_t n = (~not_n_minus_m & 0xffff) + (m & 0xffff);

		if (n) {
			hz = hz * (m & 0xffff) / n;
		}
	}
	return (uint32_t)hz;
}

static bool
clocks_on(void)
{
	wr(GCC_VOTE, rd(GCC_VOTE) | VOTE_QUP0_CORE_2X | VOTE_QUP0_CORE | VOTE_QUP0_M_AHB | VOTE_QUP0_S_AHB);
	if (rd(GCC_QUP0_SE4_DFSR) & 1) {
		for (uint32_t level = 0; level < 8; level++) {
			uint32_t hz = rcg_rate(rd(GCC_QUP0_SE4_PERF_CFG(level)), rd(GCC_QUP0_SE4_PERF_M(level)),
			    rd(GCC_QUP0_SE4_PERF_N(level)));

			if (hz >= 8000000 && (se_source_hz == 0 || hz < se_source_hz)) {
				se_source_hz = hz;
				se_clock_select = level;
			}
		}
		if (se_source_hz == 0) {
			for (uint32_t level = 0; level < 8; level++) {
				uint32_t hz = rcg_rate(rd(GCC_QUP0_SE4_PERF_CFG(level)), rd(GCC_QUP0_SE4_PERF_M(level)),
				    rd(GCC_QUP0_SE4_PERF_N(level)));

				if (hz >= 4000000 && (se_source_hz == 0 || hz < se_source_hz)) {
					se_source_hz = hz;
					se_clock_select = level;
				}
			}
		}
		if (se_source_hz == 0) {
			printf("psyche-touch: no usable preset clock rate\n");
			return false;
		}
	} else {
		wr(GCC_QUP0_SE4_CFG, (rd(GCC_QUP0_SE4_CFG) & ~0x371fu) | 1);
		wr(GCC_QUP0_SE4_CMD, rd(GCC_QUP0_SE4_CMD) | 1);
		for (int i = 0; i < 500 && (rd(GCC_QUP0_SE4_CMD) & 1); i++) {
			sleep_us(10);
		}
		if (rd(GCC_QUP0_SE4_CMD) & 1) {
			printf("psyche-touch: the serial engine's clock does not take its configuration (%#x)\n",
			    rd(GCC_QUP0_SE4_CMD));
			return false;
		}
		se_source_hz = XO_HZ;
		se_clock_select = 0;
	}
	wr(GCC_VOTE, rd(GCC_VOTE) | VOTE_QUP0_SE4);
	for (int i = 0; i < 1000; i++) {
		if (clock_running(rd(GCC_QUP0_M_AHB_CBCR)) && clock_running(rd(GCC_QUP0_S_AHB_CBCR)) &&
		    clock_running(rd(GCC_QUP0_SE4_CBCR))) {
			return true;
		}
		sleep_us(10);
	}
	printf("psyche-touch: clocks stay off: %#x %#x %#x\n", rd(GCC_QUP0_M_AHB_CBCR), rd(GCC_QUP0_S_AHB_CBCR),
	    rd(GCC_QUP0_SE4_CBCR));
	return false;
}

/* ---- SPI through GENI serial engine 4 (0x990000) ----------------------------------------------- */

#define SE_PHYS                 0x00990000UL
#define SE_SIZE                 0x4000UL
#define GENI_FORCE_DEFAULT      (se + 0x020)
#define GENI_OUTPUT_CTRL        (se + 0x024)
#define GENI_CGC_CTRL           (se + 0x028)
#define GENI_STATUS             (se + 0x040)
#define GENI_SER_M_CLK_CFG      (se + 0x048)
#define GENI_IF_DISABLE_RO      (se + 0x064)
#define GENI_FW_REVISION_RO     (se + 0x068)
#define GENI_CLK_SEL            (se + 0x07c)
#define SPI_CPHA                (se + 0x224)
#define SPI_LOOPBACK            (se + 0x22c)
#define SPI_CPOL                (se + 0x230)
#define SPI_DEMUX_OUTPUT_INV    (se + 0x24c)
#define SPI_DEMUX_SEL           (se + 0x250)
#define GENI_BYTE_GRAN          (se + 0x254)
#define GENI_DMA_MODE_EN        (se + 0x258)
#define SPI_TRANS_CFG           (se + 0x25c)
#define GENI_TX_PACKING_CFG0    (se + 0x260)
#define GENI_TX_PACKING_CFG1    (se + 0x264)
#define SPI_WORD_LEN            (se + 0x268)
#define SPI_TX_TRANS_LEN        (se + 0x26c)
#define SPI_RX_TRANS_LEN        (se + 0x270)
#define SPI_DELAY_COUNTERS      (se + 0x278)
#define GENI_RX_PACKING_CFG0    (se + 0x284)
#define GENI_RX_PACKING_CFG1    (se + 0x288)
#define GENI_M_CMD0             (se + 0x600)
#define GENI_M_CMD_CTRL         (se + 0x604)
#define GENI_M_IRQ_STATUS       (se + 0x610)
#define GENI_M_IRQ_EN           (se + 0x614)
#define GENI_M_IRQ_CLEAR        (se + 0x618)
#define GENI_S_IRQ_CLEAR        (se + 0x648)
#define GENI_TX_FIFO            (se + 0x700)
#define GENI_RX_FIFO            (se + 0x780)
#define GENI_TX_FIFO_STATUS     (se + 0x800)
#define GENI_RX_FIFO_STATUS     (se + 0x804)
#define GENI_TX_WATERMARK       (se + 0x80c)
#define GENI_RX_WATERMARK       (se + 0x810)
#define GENI_RX_RFR_WATERMARK   (se + 0x814)
#define SE_DMA_TX_IRQ_CLR       (se + 0xc44)
#define SE_DMA_RX_IRQ_CLR       (se + 0xd44)
#define SE_GSI_EVENT_EN         (se + 0xe18)
#define SE_IRQ_EN               (se + 0xe1c)
#define SE_HW_PARAM_0           (se + 0xe24)
#define SE_DMA_GENERAL_CFG      (se + 0xe30)

#define M_CMD_DONE              (1u << 0)
#define M_CMD_CANCEL            (1u << 4)
#define M_CMD_ABORT             (1u << 5)
#define M_ERRORS                ((1u << 1) | (1u << 2) | (1u << 3) | (1u << 24) | (1u << 25) | (1u << 28) | (1u << 29))
#define SPI_FULL_DUPLEX         (3u << 27)

static uint32_t fifo_depth;

static const char *
geni_spi_init(uint32_t hz)
{
	uint32_t divider;

	if ((rd(GENI_FW_REVISION_RO) >> 8 & 0xff) != 1) {
		return "the serial engine has no SPI firmware";
	}
	if (rd(GENI_IF_DISABLE_RO) & 1) {
		return "the serial engine's FIFO interface is disabled";
	}
	fifo_depth = rd(SE_HW_PARAM_0) >> 16 & 0x3f;
	if (fifo_depth < 4) {
		return "the serial engine reports no FIFO";
	}
	wr(SE_GSI_EVENT_EN, 0);
	wr(GENI_M_IRQ_CLEAR, 0xffffffff);
	wr(GENI_S_IRQ_CLEAR, 0xffffffff);
	wr(SE_DMA_TX_IRQ_CLR, 0xffffffff);
	wr(SE_DMA_RX_IRQ_CLR, 0xffffffff);
	wr(GENI_CGC_CTRL, rd(GENI_CGC_CTRL) | 0x7f);
	wr(SE_DMA_GENERAL_CFG, rd(SE_DMA_GENERAL_CFG) | 0xf);
	wr(GENI_OUTPUT_CTRL, 0x7f);
	wr(GENI_FORCE_DEFAULT, 1);
	wr(GENI_DMA_MODE_EN, rd(GENI_DMA_MODE_EN) & ~1u);
	wr(GENI_RX_WATERMARK, fifo_depth - 3);
	wr(GENI_RX_RFR_WATERMARK, fifo_depth - 2);
	wr(GENI_TX_WATERMARK, 0);
	wr(SE_IRQ_EN, rd(SE_IRQ_EN) | 0xf);
	wr(GENI_M_IRQ_EN, rd(GENI_M_IRQ_EN) | 0x7fc0007f);

	/* mode 0, CS 0, 8 bits, MSB first, 4 bytes per FIFO word */
	wr(SPI_LOOPBACK, 0);
	wr(SPI_DEMUX_SEL, 0);
	wr(SPI_CPHA, 0);
	wr(SPI_CPOL, 0);
	wr(SPI_DEMUX_OUTPUT_INV, 0);
	wr(SPI_TRANS_CFG, rd(SPI_TRANS_CFG) & ~2u);
	wr(SPI_DELAY_COUNTERS, 0);
	wr(GENI_TX_PACKING_CFG0, 0x0007f8fe);
	wr(GENI_TX_PACKING_CFG1, 0x000ffefe);
	wr(GENI_RX_PACKING_CFG0, 0x0007f8fe);
	wr(GENI_RX_PACKING_CFG1, 0x000ffefe);
	wr(GENI_BYTE_GRAN, 0);
	wr(SPI_WORD_LEN, 8 - 4);

	divider = (se_source_hz + hz - 1) / hz;
	wr(GENI_CLK_SEL, se_clock_select & 7);
	wr(GENI_SER_M_CLK_CFG, (divider ? divider : 1) << 4 | 1);
	return NULL;
}

static void
geni_drain(uint8_t *rx, uint32_t length, uint32_t *received)
{
	uint32_t status = rd(GENI_RX_FIFO_STATUS), words = status & 0x01ffffff, bytes = words * 4;

	if (status & 0x80000000u) {
		uint32_t valid = status >> 28 & 7;

		if (valid && valid < 4) {
			bytes -= 4 - valid;
		}
	}
	for (uint32_t i = 0; i < words; i++) {
		uint32_t word = rd(GENI_RX_FIFO);

		for (int j = 0; j < 4 && bytes; j++, bytes--) {
			if (*received < length) {
				if (rx) {
					rx[*received] = (uint8_t)(word >> (8 * j));
				}
				(*received)++;
			}
		}
	}
}

static void
geni_recover(void)
{
	wr(GENI_M_CMD_CTRL, 1u << 2);
	for (int i = 0; i < 2000 && !(rd(GENI_M_IRQ_STATUS) & M_CMD_CANCEL); i++) {
		sleep_us(100);
	}
	if (!(rd(GENI_M_IRQ_STATUS) & M_CMD_CANCEL)) {
		wr(GENI_M_CMD_CTRL, 1u << 1);
		for (int i = 0; i < 2000 && !(rd(GENI_M_IRQ_STATUS) & M_CMD_ABORT); i++) {
			sleep_us(100);
		}
	}
	for (int i = 0; i < 64 && (rd(GENI_RX_FIFO_STATUS) & 0x01ffffff); i++) {
		(void)rd(GENI_RX_FIFO);
	}
	wr(GENI_M_IRQ_CLEAR, 0xffffffff);
}

static bool
geni_transfer(const uint8_t *tx, uint8_t *rx, uint32_t length)
{
	static unsigned complaints;
	uint32_t sent = 0, received = 0, status = 0;
	uint64_t deadline;

	for (int i = 0; rd(GENI_STATUS) & 1; i++) {
		if (i > 2000) {
			geni_recover();
			break;
		}
		sleep_us(100);
	}
	wr(GENI_M_IRQ_CLEAR, 0xffffffff);
	wr(SPI_TX_TRANS_LEN, length);
	wr(SPI_RX_TRANS_LEN, length);
	wr(GENI_M_CMD0, SPI_FULL_DUPLEX);
	clock_interval_to_deadline(200, NSEC_PER_MSEC, &deadline);
	while (mach_absolute_time() < deadline) {
		while (sent < length && (rd(GENI_TX_FIFO_STATUS) & 0x0fffffff) + 1 < fifo_depth) {
			uint32_t word = 0;

			for (int j = 0; j < 4 && sent < length; j++, sent++) {
				word |= (uint32_t)(tx ? tx[sent] : 0) << (8 * j);
			}
			wr(GENI_TX_FIFO, word);
		}
		status = rd(GENI_M_IRQ_STATUS);
		geni_drain(rx, length, &received);
		if (status & M_ERRORS) {
			break;
		}
		if (status & M_CMD_DONE) {
			geni_drain(rx, length, &received);
			wr(GENI_M_IRQ_CLEAR, status);
			if (received == length) {
				return true;
			}
			break;
		}
	}
	if (complaints++ < 8) {
		printf("psyche-touch: SPI transfer of %u bytes failed: status %#x, sent %u, received %u\n", length, status,
		    sent, received);
	}
	geni_recover();
	return false;
}

/* ---- SPI bitbang fallback on the same pins ----------------------------------------------------- */

static unsigned bitbang_in = PIN_MISO, bitbang_out = PIN_MOSI;

static void
bitbang_init(void)
{
	gpio_output(PIN_CS, true, PULL_NONE, 6);
	gpio_output(PIN_CLK, false, PULL_NONE, 6);
	gpio_output(bitbang_out, false, PULL_NONE, 6);
	gpio_configure(bitbang_in, 0, PULL_NONE, 2, false);
}

static bool
bitbang_transfer(const uint8_t *tx, uint8_t *rx, uint32_t length)
{
	gpio_set(PIN_CS, false);
	for (uint32_t i = 0; i < length; i++) {
		uint8_t out = tx ? tx[i] : 0, in = 0;

		for (int bit = 7; bit >= 0; bit--) {
			gpio_set(bitbang_out, out >> bit & 1);
			gpio_set(PIN_CLK, true);
			in = (uint8_t)(in << 1 | gpio_get(bitbang_in));
			gpio_set(PIN_CLK, false);
		}
		if (rx) {
			rx[i] = in;
		}
	}
	gpio_set(PIN_CS, true);
	return true;
}

static bool (*spi_transfer)(const uint8_t *tx, uint8_t *rx, uint32_t length);

/* ---- STMicroelectronics ST FTS (FTM5) protocol ------------------------------------------------- */

#define STFTS_MAX_CONTACTS      10
#define STFTS_EVENT_SIZE        8
#define STFTS_MAX_EVENTS        32
#define STFTS_AXIS_X            10800u
#define STFTS_AXIS_Y            24000u

#define STFTS_CMD_REG_READ      0xfbu   /* FTS_CMD_HW_REG_R (SPI) */
#define STFTS_CMD_FIFO_READ     0x87u   /* FIFO_CMD_READALL / READONE */
#define STFTS_CMD_SCAN_MODE     0xa0u   /* FTS_CMD_SCAN_MODE */

#define STFTS_EVT_EMPTY         0x00u
#define STFTS_EVT_ENTER_NIB     0x10u
#define STFTS_EVT_MOTION_NIB    0x20u
#define STFTS_EVT_LEAVE_NIB     0x30u

static struct {
	bool down;
	uint32_t x, y;
} contact[STFTS_MAX_CONTACTS];

static bool
stfts_probe(bool reset_first)
{
	uint8_t tx[10] = { STFTS_CMD_REG_READ, 0x20, 0x00, 0x00, 0x00, 0x00, 0, 0, 0, 0 };
	uint8_t rx[10] = { 0 };

	if (reset_first) {
		gpio_set(PIN_RESET, false);
		sleep_ms(10);
		gpio_set(PIN_RESET, true);
		sleep_ms(80);
	}
	for (int attempt = 0; attempt < 5; attempt++) {
		memset(rx, 0, sizeof(rx));
		if (spi_transfer(tx, rx, sizeof(tx))) {
			uint8_t id0 = rx[6], id1 = rx[7];

			if (!((id0 == 0x00 && id1 == 0x00) || (id0 == 0xff && id1 == 0xff))) {
				touch_say("psyche-touch: ST FTS chip_id=%02x%02x (attempt %d)\n", id0, id1, attempt + 1);
				return true;
			}
		}
		sleep_ms(20);
	}
	return false;
}

static bool
stfts_enable_scan(void)
{
	uint8_t tx[3] = { STFTS_CMD_SCAN_MODE, 0x00, 0x01 };
	uint8_t rx[3] = { 0 };

	return spi_transfer(tx, rx, sizeof(tx));
}

static bool
stfts_read_one_event(uint8_t evt[STFTS_EVENT_SIZE])
{
	uint8_t tx[2 + STFTS_EVENT_SIZE] = { STFTS_CMD_FIFO_READ, 0x00 };
	uint8_t rx[2 + STFTS_EVENT_SIZE] = { 0 };

	if (!spi_transfer(tx, rx, sizeof(tx))) {
		return false;
	}
	memcpy(evt, rx + 2, STFTS_EVENT_SIZE);
	return true;
}

static bool
touching(void)
{
	for (uint32_t i = 0; i < STFTS_MAX_CONTACTS; i++) {
		if (contact[i].down) {
			return true;
		}
	}
	return false;
}

static void
stfts_handle_pointer(uint8_t enib, const uint8_t evt[STFTS_EVENT_SIZE])
{
	static unsigned shown;
	uint32_t tid = (evt[1] >> 4) & 0x0fu;
	uint32_t raw_x, raw_y, x, y;

	if (tid >= STFTS_MAX_CONTACTS) {
		return;
	}
	if (enib == STFTS_EVT_LEAVE_NIB) {
		if (contact[tid].down) {
			contact[tid].down = false;
			hakios_touch_post(HAKIOS_TOUCH_UP, tid, contact[tid].x, contact[tid].y);
		}
		return;
	}
	raw_x = (uint32_t)evt[2] | ((uint32_t)evt[3] << 8);
	raw_y = (uint32_t)evt[4] | ((uint32_t)evt[5] << 8);
	if (raw_x > STFTS_AXIS_X) {
		raw_x = STFTS_AXIS_X;
	}
	if (raw_y > STFTS_AXIS_Y) {
		raw_y = STFTS_AXIS_Y;
	}
	switch (flip) {
	case 1: raw_x = STFTS_AXIS_X - raw_x; break;
	case 2: raw_y = STFTS_AXIS_Y - raw_y; break;
	case 3: raw_x = STFTS_AXIS_X - raw_x; raw_y = STFTS_AXIS_Y - raw_y; break;
	}
	x = (uint32_t)(((uint64_t)raw_x * 65535u) / STFTS_AXIS_X);
	y = (uint32_t)(((uint64_t)raw_y * 65535u) / STFTS_AXIS_Y);
	seen.touches++;
	seen.last_x = x;
	seen.last_y = y;

	if (!contact[tid].down) {
		contact[tid].down = true;
		contact[tid].x = x;
		contact[tid].y = y;
		hakios_touch_post(HAKIOS_TOUCH_DOWN, tid, x, y);
		if (shown++ < 8) {
			printf("psyche-touch: finger %u down at %u, %u (raw %u, %u)\n", tid, x, y, raw_x, raw_y);
		}
	} else if (contact[tid].x != x || contact[tid].y != y) {
		contact[tid].x = x;
		contact[tid].y = y;
		hakios_touch_post(HAKIOS_TOUCH_MOVE, tid, x, y);
	}
}

static void
touch_poll(void)
{
	uint8_t evt[STFTS_EVENT_SIZE];
	bool any = false;

	seen.polls++;
	for (unsigned n = 0; n < STFTS_MAX_EVENTS; n++) {
		if (!stfts_read_one_event(evt)) {
			seen.bad++;
			return;
		}
		uint8_t eid = evt[0];
		if (eid == STFTS_EVT_EMPTY || eid == 0xffu) {
			break;
		}
		any = true;
		uint8_t enib = eid & 0xf0u;
		if ((eid & 0x03u) == 0x03u &&
		    (enib == STFTS_EVT_ENTER_NIB || enib == STFTS_EVT_MOTION_NIB || enib == STFTS_EVT_LEAVE_NIB)) {
			stfts_handle_pointer(enib, evt);
		}
		if ((evt[7] & 0x1fu) == 0u) {
			break;
		}
	}
	if (any) {
		seen.reports++;
	}
}

/* ---- bring-up and polling thread --------------------------------------------------------------- */

static void
power_on(void)
{
	gpio_output(PIN_RESET, false, PULL_UP, 8);
	gpio_configure(PIN_INT, 0, PULL_UP, 8, false);
	sleep_ms(1);
	/* Xiaomi 12X (psyche): VDD = L7A (1.8 V), AVDD = L10C (3.0 V) */
	ldo_on("ldoa7", 1800);
	sleep_ms(1);
	ldo_on("ldoc10", 3000);
	sleep_ms(10);
}

static void
use_engine_pins(void)
{
	gpio_configure(PIN_MISO, PIN_FUNCTION_SPI, PULL_NONE, 6, false);
	gpio_configure(PIN_MOSI, PIN_FUNCTION_SPI, PULL_NONE, 6, false);
	gpio_configure(PIN_CLK, PIN_FUNCTION_SPI, PULL_NONE, 6, false);
	gpio_configure(PIN_CS, PIN_FUNCTION_SPI, PULL_NONE, 6, false);
}

static bool
bring_up(void)
{
	const char *problem = "its clocks cannot be turned on";

	power_on();
	if (clocks_on()) {
		uint32_t spi_hz = 8000000;

		PE_parse_boot_argn("touch_spi_hz", &spi_hz, sizeof(spi_hz));
		if (spi_hz < 100000 || spi_hz > 8000000) {
			spi_hz = 8000000;
		}
		printf("psyche-touch: QUP0 SE4 SPI at %u Hz (source %u Hz, select %u)\n", spi_hz, se_source_hz,
		    se_clock_select);
		problem = geni_spi_init(spi_hz);
	}
	if (problem == NULL) {
		use_engine_pins();
		spi_transfer = geni_transfer;
		if (stfts_probe(true)) {
			return true;
		}
		printf("psyche-touch: no answer through GENI SPI; trying pins by hand\n");
	} else {
		printf("psyche-touch: %s; driving pins by hand\n", problem);
	}

	spi_transfer = bitbang_transfer;
	for (int attempt = 0; attempt < 2; attempt++) {
		bitbang_in = attempt == 0 ? PIN_MISO : PIN_MOSI;
		bitbang_out = attempt == 0 ? PIN_MOSI : PIN_MISO;
		bitbang_init();
		if (stfts_probe(true)) {
			printf("psyche-touch: ST FTS answered on bitbang pins (data in on gpio%u)\n", bitbang_in);
			return true;
		}
	}
	return false;
}

static void
touch_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint32_t poll_us = 1000;
	unsigned idle = 0, idle_looks;

	PE_parse_boot_argn("touch_poll_us", &poll_us, sizeof(poll_us));
	if (poll_us < 250 || poll_us > 100000) {
		poll_us = 1000;
	}
	idle_looks = 16000 / poll_us;
	if (idle_looks < 1) {
		idle_looks = 1;
	}

	tlmm_north = ml_io_map(TLMM_NORTH_PHYS, TLMM_NORTH_SIZE);
	tlmm_south = ml_io_map(TLMM_SOUTH_PHYS, TLMM_SOUTH_SIZE);
	gcc = ml_io_map(GCC_PHYS, GCC_SIZE);
	se = ml_io_map(SE_PHYS, SE_SIZE);
	lck_mtx_lock(&hakios_rsc_lock);
	if (rsc == 0) {
		rsc = ml_io_map(RSC_PHYS, RSC_SIZE);
		cmd_db = ml_io_map_wcomb(CMD_DB_PHYS, CMD_DB_SIZE);
	}
	lck_mtx_unlock(&hakios_rsc_lock);

	if (!bring_up()) {
		touch_say("psyche-touch: no ST FTS touch screen detected\n");
		thread_terminate(current_thread());
		return;
	}
	if (stfts_enable_scan()) {
		touch_say("psyche-touch: ST FTS scan mode enabled (0xA0 0x00 0x01)\n");
	}
	touch_say("psyche-touch: ready; polling IRQ GPIO%u every %u us\n", PIN_INT, poll_us);

	for (unsigned tick = 1;; tick++) {
		if (!gpio_get(PIN_INT) || (touching() && ++idle >= idle_looks)) {
			idle = 0;
			touch_poll();
		}
		if (tick % (60 * (1000000 / poll_us)) == 0) {
			printf("psyche-touch: %u reports in %u polls (%u bad), %u pointer events, last (%u, %u), irq=%s\n",
			    seen.reports, seen.polls, seen.bad, seen.touches, seen.last_x, seen.last_y,
			    gpio_get(PIN_INT) ? "high" : "low");
		}
		sleep_us(poll_us);
	}
}

static void
hakios_psyche_touch_init(void)
{
	uint32_t enabled = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("touchscreen", &enabled, sizeof(enabled)) || !enabled) {
		return;
	}
	PE_parse_boot_argn("touch_flip", &flip, sizeof(flip));
	if (kernel_thread_start(touch_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, hakios_psyche_touch_init);

/* Alias for thyme_mic.c RPMh regulator requests on SM8250-AC */
int
umi_rpmh_vreg_enable(const char *resource, unsigned mv)
{
	return hakios_munch_vreg(resource, (uint32_t)mv, true, VRM_MODE_LDO_HPM) ? 0 : -1;
}
