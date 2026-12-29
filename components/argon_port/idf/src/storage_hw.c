/*
 * ArgonOS port: ESP-IDF - littlefs on flash, FAT on a card.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <argon/port/storage.h>

#include "driver/sdmmc_host.h"
#include "driver/sdspi_host.h"
#include "driver/gpio.h"
#include "soc/soc_caps.h"
#include "driver/spi_common.h"
#include "esp_heap_caps.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

/* How many files may be open on the card at once. */
#define AG_PORT_SD_MAX_FILES 8

/* The chip numbers SPI hosts from one below what the schematic calls them. */
#define AG_PORT_SPI_HOST_OF(chip) ((chip) - 1)

/* io_hw.c: the host has a device of another driver on it */
void ag_port_spi_host_shared(int host);

ag_err_t ag_port_sysfs_mount(const char *label, const char *base_path,
                             bool format_if_needed)
{
    if (label == NULL || base_path == NULL) {
        return -AG_EINVAL;
    }

    const esp_vfs_littlefs_conf_t cfg = {
        .base_path = base_path,
        .partition_label = label,
        .format_if_mount_failed = format_if_needed,
        .dont_mount = false,
    };
    return (esp_vfs_littlefs_register(&cfg) == ESP_OK) ? AG_OK : -AG_EIO;
}

ag_err_t ag_port_sysfs_unmount(const char *label)
{
    if (label == NULL) {
        return -AG_EINVAL;
    }
    return (esp_vfs_littlefs_unregister(label) == ESP_OK) ? AG_OK : -AG_EIO;
}

ag_err_t ag_port_sysfs_space(const char *label, uint64_t *total, uint64_t *used)
{
    if (label == NULL || total == NULL || used == NULL) {
        return -AG_EINVAL;
    }

    size_t bytes_total = 0;
    size_t bytes_used = 0;
    if (esp_littlefs_info(label, &bytes_total, &bytes_used) != ESP_OK) {
        return -AG_EIO;
    }
    *total = (uint64_t)bytes_total;
    *used = (uint64_t)bytes_used;
    return AG_OK;
}

/* ---------------------------------------------------------------------- */
/* Removable media                                                        */
/* ---------------------------------------------------------------------- */

/*
 * A SPARE BUFFER FOR WHEN DMA MEMORY HAS RUN OUT.
 *
 * Data for PSRAM goes through a DMA buffer that ESP-IDF allocates at every
 * transfer: up to sixteen sectors, half as many when there is no such block, and
 * at one sector an error - which reached programs as "I/O error" from a card with
 * nothing wrong with it (S3-CAM, 29 Dec: QUILT beside MORPH, two to six times a
 * minute while slots were changed).  The large buffer is still the first choice,
 * because one command for sixteen sectors is much faster than sixteen; the spare
 * is what is left instead of the error.
 *
 * Eight sectors where there is PSRAM: 128 KB with no DMA memory free is read in
 * 142 ms, against 128 ms with plenty and 340 ms through one sector.  One sector
 * where there is none: memory there is dear, and what programs read into is
 * mostly reached by DMA as it is.
 *
 * One spare is enough and needs no lock of its own: every transfer that is not
 * direct comes from FatFs, which holds the volume's lock.  The device node reads
 * the card past FatFs, but into a DMA buffer, so it never gets to the spare.
 */
static uint8_t *s_spare; /* kept from the first mount on */
static size_t   s_spare_bytes;

esp_err_t __real_sdmmc_read_sectors(sdmmc_card_t *card, void *dst, size_t start,
                                    size_t count);
esp_err_t __real_sdmmc_write_sectors(sdmmc_card_t *card, const void *src,
                                     size_t start, size_t count);
esp_err_t __wrap_sdmmc_read_sectors(sdmmc_card_t *card, void *dst, size_t start,
                                    size_t count);
esp_err_t __wrap_sdmmc_write_sectors(sdmmc_card_t *card, const void *src,
                                     size_t start, size_t count);

/* The buffer to go through: *own is to be freed.  NULL: ESP-IDF needs none, or
 * there is no spare and it is to answer for itself. */
static void *bounce_for(sdmmc_card_t *card, const void *mem, size_t count,
                        void **own)
{
    const size_t ss = (size_t)card->csd.sector_size;

    *own = NULL;
    if (count == 0 || s_spare == NULL || ss > s_spare_bytes ||
        card->host.dma_aligned_buffer != NULL) {
        return NULL;
    }
    if (card->host.check_buffer_alignment(card->host.slot, mem, ss * count)
#if !SOC_SDMMC_PSRAM_DMA_CAPABLE
        && !esp_ptr_external_ram(mem)
#endif
    ) {
        return NULL;
    }

    size_t n = card->host.unaligned_multi_block_rw_max_chunk_size;
    if (n > count) {
        n = count;
    }
    /* a block no larger than the spare is not worth taking from others */
    for (; n > 0 && *own == NULL && (n * ss > s_spare_bytes || n == count); n /= 2) {
        *own = heap_caps_malloc(n * ss, MALLOC_CAP_DMA);
    }
    if (*own != NULL) {
        return *own;
    }

    static bool s_said;
    if (!s_said) {
        s_said = true;
        ESP_LOGW("sd", "no DMA memory for a transfer: the spare buffer is used");
    }
    return s_spare;
}

esp_err_t __wrap_sdmmc_read_sectors(sdmmc_card_t *card, void *dst, size_t start,
                                    size_t count)
{
    void       *own;
    void *const buf = bounce_for(card, dst, count, &own);
    if (buf == NULL) {
        return __real_sdmmc_read_sectors(card, dst, start, count);
    }
    card->host.dma_aligned_buffer = buf;
    const esp_err_t err = __real_sdmmc_read_sectors(card, dst, start, count);
    card->host.dma_aligned_buffer = NULL;
    free(own);
    return err;
}

esp_err_t __wrap_sdmmc_write_sectors(sdmmc_card_t *card, const void *src,
                                     size_t start, size_t count)
{
    void       *own;
    void *const buf = bounce_for(card, src, count, &own);
    if (buf == NULL) {
        return __real_sdmmc_write_sectors(card, src, start, count);
    }
    card->host.dma_aligned_buffer = buf;
    const esp_err_t err = __real_sdmmc_write_sectors(card, src, start, count);
    card->host.dma_aligned_buffer = NULL;
    free(own);
    return err;
}

static esp_vfs_fat_mount_config_t mount_config(bool allow_format)
{
    const esp_vfs_fat_mount_config_t cfg = {
        .max_files = AG_PORT_SD_MAX_FILES,
        .format_if_mount_failed = allow_format,
        .allocation_unit_size = 16 * 1024,
    };
    return cfg;
}

/*
 * The card on its own four-wire bus, on the parts that have one.
 *
 * Not every one does.  The C6 has no SDMMC host peripheral at all - the whole
 * of driver/sdmmc_host.h is empty there - so a card on that board is on SPI or
 * it is nowhere, and BOARD.CFG saying `interface = sdmmc` has to be an answer
 * rather than a build failure.
 */
#if SOC_SDMMC_HOST_SUPPORTED

static esp_err_t mount_native(const ag_port_sd_cfg_t *sd, const char *base,
                              bool allow_format, sdmmc_card_t **out)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = (int)sd->max_khz;

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = sd->width;
    /* Boards rarely fit the external pull-ups the SD specification asks for. */
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

#ifdef SOC_SDMMC_USE_GPIO_MATRIX
    slot.clk = sd->clk;
    slot.cmd = sd->cmd;
    slot.d0 = sd->d0;
    if (sd->width == 4) {
        slot.d1 = sd->d1;
        slot.d2 = sd->d2;
        slot.d3 = sd->d3;
    }
#endif

    const esp_vfs_fat_mount_config_t cfg = mount_config(allow_format);
    return esp_vfs_fat_sdmmc_mount(base, &host, &slot, &cfg, out);
}

#else /* !SOC_SDMMC_HOST_SUPPORTED */

static esp_err_t mount_native(const ag_port_sd_cfg_t *sd, const char *base,
                              bool allow_format, sdmmc_card_t **out)
{
    (void)sd;
    (void)base;
    (void)allow_format;
    (void)out;
    return ESP_ERR_NOT_SUPPORTED;
}

#endif /* SOC_SDMMC_HOST_SUPPORTED */

static esp_err_t mount_spi(const ag_port_sd_cfg_t *sd, const char *base,
                           bool allow_format, sdmmc_card_t **out)
{
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = AG_PORT_SPI_HOST_OF((int)sd->spi_host);
    /* the card's driver uses the host directly: no polled writes on it */
    ag_port_spi_host_shared(host.slot);
    host.max_freq_khz = (int)sd->max_khz;

    const spi_bus_config_t bus = {
        .mosi_io_num = sd->mosi,
        .miso_io_num = sd->miso,
        .sclk_io_num = sd->sck,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };

    /*
     * THE PANEL'S CHIP SELECT, HELD HIGH WHILE THE CARD IS TALKED TO.
     *
     * On a board where the display and the slot share one SPI bus - SCLK,
     * MOSI and MISO go to both and only the chip selects tell them apart -
     * the card is readable only while the panel is deselected.  That is
     * normally free, because a chip select idles high; it is not free when
     * the panel's CS is also a strapping pin.  GPIO 45 on the Waveshare
     * ESP32-S3-Touch-LCD-2 is exactly that: it comes out of reset pulled low,
     * so the ST7789 reads itself as selected, drives its SDO onto MISO - the
     * wire the card answers on - and the card's replies arrive corrupted.
     *
     * Measured on that board, one boot, A/B/A, with the vendor's own card
     * example: drive GPIO 45 high before touching the card -> the card mounts
     * (SDHC, 7690 MB, FAT32); leave it as it comes out of reset -> the mount
     * fails, `sdmmc_init_ocr: send_cond (1) returned 0x109`, which is
     * ESP_ERR_INVALID_CRC; high again -> mounts.
     *
     * So it has to be an OUTPUT driving HIGH before spi_bus_initialize() and
     * before the first card command.  Why here and not in a driver: the card
     * is mounted at the MEDIA stage and loadable .SYS drivers load at MODULES,
     * which runs after it, so at this point nothing owns the panel yet - the
     * ST7789 driver that would hold this line is not loaded.  BOARD.CFG sets
     * it with `sd.cs_hold`; a board that does not set it never reaches this
     * block, and the pin it names is not the card's own CS (`sd.cs` above),
     * which stays the business of the SPI device below.
     */
    if (sd->cs_hold >= 0) {
        const gpio_config_t hold = {
            .pin_bit_mask = 1ULL << (unsigned)sd->cs_hold,
            .mode = GPIO_MODE_INPUT_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        const esp_err_t gerr = gpio_config(&hold);
        if (gerr != ESP_OK) {
            return gerr;
        }
        /* Driven before the bus exists, so it is high for the whole mount. */
        gpio_set_level((gpio_num_t)sd->cs_hold, 1);
    }

    /*
     * Remembered, because asking twice is not free of consequence.
     *
     * A second spi_bus_initialize on a live bus returns ESP_ERR_INVALID_STATE,
     * which is harmless and handled below - but ESP-IDF logs it as an error on
     * the way out, and that line lands on the console every time a card is
     * mounted again after `eject`.  A red line that means nothing is worse than
     * no line: it trains whoever is watching to ignore the ones that matter.
     *
     * The bus stays up across an unmount on purpose - the card is what left, not
     * the wires - so this only skips work already done.
     */
    static bool s_bus_up[SPI_HOST_MAX];
    esp_err_t   err = ESP_OK;

    if (host.slot >= 0 && host.slot < SPI_HOST_MAX && s_bus_up[host.slot]) {
        err = ESP_OK;
    } else {
        err = spi_bus_initialize((spi_host_device_t)host.slot, &bus,
                                 SPI_DMA_CH_AUTO);
        /* Somebody else may already own the bus, which is fine. */
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return err;
        }
        if (host.slot >= 0 && host.slot < SPI_HOST_MAX) {
            s_bus_up[host.slot] = true;
        }
        err = ESP_OK;
    }

    sdspi_device_config_t device = SDSPI_DEVICE_CONFIG_DEFAULT();
    device.gpio_cs = sd->cs;
    device.host_id = (spi_host_device_t)host.slot;

    const esp_vfs_fat_mount_config_t cfg = mount_config(allow_format);
    return esp_vfs_fat_sdspi_mount(base, &host, &device, &cfg, out);
}

ag_err_t ag_port_sd_mount(const ag_port_sd_cfg_t *cfg, const char *base_path,
                          bool allow_format, ag_port_sd_t *out)
{
    if (cfg == NULL || base_path == NULL || out == NULL) {
        return -AG_EINVAL;
    }
    if (cfg->kind == AG_PORT_SD_NONE) {
        return -AG_ENODEV;
    }

    sdmmc_card_t   *card = NULL;
    const esp_err_t err = (cfg->kind == AG_PORT_SD_NATIVE)
                              ? mount_native(cfg, base_path, allow_format, &card)
                              : mount_spi(cfg, base_path, allow_format, &card);
    if (err != ESP_OK) {
        return -AG_EIO;
    }
    if (s_spare == NULL) { /* without it the card works as it did before */
        s_spare_bytes = heap_caps_get_total_size(MALLOC_CAP_SPIRAM) ? 4096u : 512u;
        s_spare = heap_caps_malloc(s_spare_bytes, MALLOC_CAP_DMA);
    }
    *out = card;
    return AG_OK;
}

ag_err_t ag_port_sd_unmount(const char *base_path, ag_port_sd_t card)
{
    if (base_path == NULL || card == NULL) {
        return -AG_EINVAL;
    }
    return (esp_vfs_fat_sdcard_unmount(base_path, (sdmmc_card_t *)card) == ESP_OK)
               ? AG_OK
               : -AG_EIO;
}

uint32_t ag_port_sd_sector_size(ag_port_sd_t card)
{
    if (card == NULL) {
        return 0u;
    }
    const sdmmc_card_t *c = (const sdmmc_card_t *)card;
    return (c->csd.sector_size > 0) ? (uint32_t)c->csd.sector_size : 512u;
}

uint64_t ag_port_sd_sectors(ag_port_sd_t card)
{
    return (card != NULL) ? (uint64_t)((const sdmmc_card_t *)card)->csd.capacity
                          : 0u;
}

ag_err_t ag_port_sd_read_sectors(ag_port_sd_t card, uint64_t sector, void *buf,
                                 uint32_t count)
{
    if (card == NULL || buf == NULL || count == 0) {
        return -AG_EINVAL;
    }
    return (sdmmc_read_sectors((sdmmc_card_t *)card, buf, (size_t)sector,
                               (size_t)count) == ESP_OK)
               ? AG_OK
               : -AG_EIO;
}

ag_err_t ag_port_media_space(const char *base_path, uint64_t *total,
                             uint64_t *avail)
{
    if (base_path == NULL || total == NULL || avail == NULL) {
        return -AG_EINVAL;
    }

    uint64_t bytes_total = 0;
    uint64_t bytes_free = 0;
    if (esp_vfs_fat_info(base_path, &bytes_total, &bytes_free) != ESP_OK) {
        return -AG_EIO;
    }
    *total = bytes_total;
    *avail = bytes_free;
    return AG_OK;
}
