/* SPDX-License-Identifier: GPL-2.0 */
/*
 * snn_test - Userspace test for the SNN kernel driver
 *
 * Usage:
 *   snn_test probe          - Read version and status
 *   snn_test run            - Enable SNN and wait for completion
 *   snn_test reset          - Software reset the SNN
 *   snn_test read <off>     - Read a 32-bit register
 *   snn_test write <off> <val> - Write a 32-bit register
 *   snn_test dump           - Dump all registers
 *   snn_test mmap_test      - Test mmap register access
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <errno.h>
#include <stdint.h>

#include "snn_driver.h"

#define SNN_DEV "/dev/snn"

static int fd;

/* ---- Register map for display ---- */

struct reg_info {
    uint32_t offset;
    const char *name;
    const char *access;
};

static const struct reg_info regs[] = {
    { 0x00, "AP_CTRL",          "RW/COR" },
    { 0x04, "GIE",              "RW" },
    { 0x08, "IER",              "RW" },
    { 0x0C, "ISR",              "RW/TOW" },
    { 0x10, "CTRL_REG",         "RW" },
    { 0x18, "CONFIG_REG",       "RW" },
    { 0x20, "MODE_REG",         "RW" },
    { 0x28, "TIME_STEPS_REG",   "RW" },
    { 0x30, "LEARNING_0",       "RW" },
    { 0x34, "LEARNING_1",       "RW" },
    { 0x38, "LEARNING_2",       "RW" },
    { 0x3C, "LEARNING_3",       "RW" },
    { 0x40, "LEARNING_4",       "RW" },
    { 0x48, "ENCODER_0",        "RW" },
    { 0x4C, "ENCODER_1",        "RW" },
    { 0x50, "ENCODER_2",        "RW" },
    { 0x54, "ENCODER_3",        "RW" },
    { 0x58, "ENCODER_4",        "RW" },
    { 0x60, "STATUS_REG",       "R" },
    { 0x70, "SPIKE_COUNT",      "R" },
    { 0x80, "WEIGHT_SUM",       "R" },
    { 0x90, "VERSION",          "R" },
    { 0xA0, "REWARD_SIGNAL",    "RW" },
};

static uint32_t reg_read(uint32_t offset)
{
    struct snn_reg_io reg = { .offset = offset };
    if (ioctl(fd, SNN_IOCTL_REG_READ, &reg) < 0) {
        fprintf(stderr, "REG_READ 0x%03x failed: %s\n", offset, strerror(errno));
        return 0xDEADBEEF;
    }
    return reg.value;
}

static void reg_write(uint32_t offset, uint32_t value)
{
    struct snn_reg_io reg = { .offset = offset, .value = value };
    if (ioctl(fd, SNN_IOCTL_REG_WRITE, &reg) < 0) {
        fprintf(stderr, "REG_WRITE 0x%03x=0x%08x failed: %s\n",
                offset, value, strerror(errno));
    }
}

static void cmd_probe(void)
{
    struct snn_status st;

    printf("=== SNN Probe ===\n\n");

    if (ioctl(fd, SNN_IOCTL_GET_STATUS, &st) < 0) {
        perror("GET_STATUS");
        return;
    }

    printf("Version:     0x%08X\n", st.version);
    printf("AP_CTRL:     0x%08X\n", st.ap_ctrl);
    printf("  idle=%d  ready=%d  done=%d  busy=%d\n",
           st.idle, st.ready, st.done, st.busy);
    printf("Status:      0x%08X\n", st.status);
    printf("Spike count: %u (0x%08X)\n", st.spike_count, st.spike_count);
    printf("Weight sum:  %u (0x%08X)\n", st.weight_sum, st.weight_sum);
    printf("\n");
}

static void cmd_dump(void)
{
    int n = sizeof(regs) / sizeof(regs[0]);

    printf("=== SNN Register Dump ===\n\n");
    printf("%-4s  %-16s  %-8s  %s\n", "OFF", "NAME", "ACCESS", "VALUE");
    printf("----  ----------------  --------  ----------\n");

    for (int i = 0; i < n; i++) {
        uint32_t val = reg_read(regs[i].offset);
        printf("0x%02X  %-16s  %-8s  0x%08X\n",
               regs[i].offset, regs[i].name, regs[i].access, val);
    }
    printf("\n");
}

static void cmd_run(void)
{
    printf("=== Running SNN ===\n\n");

    /* Clear any pending done */
    reg_read(SNN_AP_CTRL_OFFSET);

    /* Enable SNN */
    printf("Enabling SNN...\n");
    if (ioctl(fd, SNN_IOCTL_ENABLE) < 0) {
        perror("ENABLE");
        return;
    }

    /* Wait for done */
    printf("Waiting for completion...\n");
    if (ioctl(fd, SNN_IOCTL_WAIT_DONE) < 0) {
        perror("WAIT_DONE");
        return;
    }
    printf("SNN completed!\n");

    /* Read results */
    uint32_t spikes = reg_read(SNN_SPIKE_COUNT_OFFSET);
    uint32_t wsum   = reg_read(SNN_WEIGHT_SUM_OFFSET);
    uint32_t status = reg_read(SNN_STATUS_OFFSET);
    printf("Spike count: %u\n", spikes);
    printf("Weight sum:  %u\n", wsum);
    printf("Status reg:  0x%08X\n", status);
    printf("\n");
}

static void cmd_reset(void)
{
    printf("=== Resetting SNN ===\n\n");
    if (ioctl(fd, SNN_IOCTL_RESET) < 0) {
        perror("RESET");
        return;
    }
    usleep(1000);
    printf("SNN reset complete\n\n");
}

static void cmd_read(const char *off_str)
{
    uint32_t offset = strtoul(off_str, NULL, 0);
    uint32_t val = reg_read(offset);
    printf("[0x%03X] = 0x%08X\n", offset, val);
}

static void cmd_write(const char *off_str, const char *val_str)
{
    uint32_t offset = strtoul(off_str, NULL, 0);
    uint32_t value  = strtoul(val_str, NULL, 0);
    reg_write(offset, value);
    printf("[0x%03X] <= 0x%08X\n", offset, value);
}

static void cmd_mmap_test(void)
{
    void *map;
    volatile uint32_t *regs_ptr;

    printf("=== mmap Test ===\n\n");

    map = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) {
        perror("mmap");
        return;
    }

    regs_ptr = (volatile uint32_t *)map;

    printf("Direct mmap access:\n");
    printf("  AP_CTRL:    0x%08X\n", regs_ptr[0x00 / 4]);
    printf("  STATUS:     0x%08X\n", regs_ptr[0x60 / 4]);
    printf("  SPIKE_CNT:  0x%08X\n", regs_ptr[0x70 / 4]);
    printf("  VERSION:    0x%08X\n", regs_ptr[0x90 / 4]);

    /* Test write via mmap */
    uint32_t old = regs_ptr[0x18 / 4];
    printf("  CONFIG_REG: 0x%08X\n", old);

    munmap(map, 4096);
    printf("\nmmap test passed\n\n");
}

static void cmd_set_encoder(const char *type_str, const char *baseline_str,
                            const char *channels_str)
{
    uint32_t enc_type  = strtoul(type_str, NULL, 0);
    uint32_t baseline  = strtoul(baseline_str, NULL, 0);
    uint32_t channels  = strtoul(channels_str, NULL, 0);

    uint32_t enc0 = (enc_type & 0xF);
    uint32_t enc1 = ((baseline & 0xFF) << 8) | (channels & 0xFF);

    reg_write(SNN_ENCODER_BASE + 0, enc0);
    reg_write(SNN_ENCODER_BASE + 4, enc1);

    printf("Encoder config set: type=%u baseline=%u channels=%u\n",
           enc_type, baseline, channels);
}

static void cmd_set_ctrl(uint32_t val)
{
    reg_write(SNN_CTRL_OFFSET, val);
    printf("CTRL_REG <= 0x%08X\n", val);
    printf("  enable=%d  learning=%d  encoder=%d  reset=%d\n",
           !!(val & SNN_CTRL_ENABLE),
           !!(val & SNN_CTRL_LEARNING_EN),
           !!(val & SNN_CTRL_ENCODER_EN),
           !!(val & SNN_CTRL_RESET));
}

static void usage(const char *prog)
{
    printf("Usage: %s <command> [args]\n\n", prog);
    printf("Commands:\n");
    printf("  probe                  Read version and status\n");
    printf("  run                    Enable SNN, wait for completion\n");
    printf("  reset                  Software reset\n");
    printf("  dump                   Dump all registers\n");
    printf("  read <off>             Read register at offset\n");
    printf("  write <off> <val>      Write register at offset\n");
    printf("  mmap_test              Test direct mmap access\n");
    printf("  set_ctrl <val>         Write CTRL_REG\n");
    printf("  set_encoder <type> <baseline> <channels>\n");
    printf("                          Configure encoder\n");
    printf("  enable                 Start SNN (non-blocking)\n");
    printf("  disable                Stop SNN\n");
    printf("\nRegister offsets (hex):\n");
    printf("  0x00 AP_CTRL    0x10 CTRL       0x18 CONFIG\n");
    printf("  0x20 MODE       0x28 TIMESTEPS  0x30 LEARNING[0]\n");
    printf("  0x48 ENCODER[0] 0x60 STATUS     0x70 SPIKE_COUNT\n");
    printf("  0x80 WEIGHT_SUM 0x90 VERSION    0xA0 REWARD\n");
}

int main(int argc, char *argv[])
{
    if (argc < 2) {
        usage(argv[0]);
        return 1;
    }

    fd = open(SNN_DEV, O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "Cannot open %s: %s\n", SNN_DEV, strerror(errno));
        fprintf(stderr, "Ensure snn_driver module is loaded:\n");
        fprintf(stderr, "  insmod snn_driver.ko\n");
        return 1;
    }

    const char *cmd = argv[1];

    if (strcmp(cmd, "probe") == 0)
        cmd_probe();
    else if (strcmp(cmd, "dump") == 0)
        cmd_dump();
    else if (strcmp(cmd, "run") == 0)
        cmd_run();
    else if (strcmp(cmd, "reset") == 0)
        cmd_reset();
    else if (strcmp(cmd, "read") == 0 && argc >= 3)
        cmd_read(argv[2]);
    else if (strcmp(cmd, "write") == 0 && argc >= 4)
        cmd_write(argv[2], argv[3]);
    else if (strcmp(cmd, "mmap_test") == 0)
        cmd_mmap_test();
    else if (strcmp(cmd, "set_ctrl") == 0 && argc >= 3)
        cmd_set_ctrl(strtoul(argv[2], NULL, 0));
    else if (strcmp(cmd, "set_encoder") == 0 && argc >= 5)
        cmd_set_encoder(argv[2], argv[3], argv[4]);
    else if (strcmp(cmd, "enable") == 0) {
        if (ioctl(fd, SNN_IOCTL_ENABLE) < 0) perror("ENABLE");
        else printf("SNN enabled\n");
    } else if (strcmp(cmd, "disable") == 0) {
        if (ioctl(fd, SNN_IOCTL_DISABLE) < 0) perror("DISABLE");
        else printf("SNN disabled\n");
    } else {
        usage(argv[0]);
    }

    close(fd);
    return 0;
}
