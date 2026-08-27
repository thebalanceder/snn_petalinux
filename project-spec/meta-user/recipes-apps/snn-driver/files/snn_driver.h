/* SPDX-License-Identifier: GPL-2.0 */
/*
 * SNN Driver - Register map and ioctl definitions
 * Based on snn_top_hls_ctrl_s_axi.v register map
 */

#ifndef _SNN_DRIVER_H_
#define _SNN_DRIVER_H_

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/ioctl.h>
#else
#include <stdint.h>
#include <sys/ioctl.h>
typedef uint32_t __u32;
typedef uint8_t __u8;
#ifndef BIT
#define BIT(x) (1UL << (x))
#endif
#endif

/* ========================================================================
 * AXI4-Lite Register Map (base = 0xA0000000)
 * ======================================================================== */

/* HLS AP Control (ap_start/ap_done/ap_idle/ap_ready) */
#define SNN_AP_CTRL_OFFSET      0x00
#define SNN_AP_GIE_OFFSET       0x04
#define SNN_AP_IER_OFFSET       0x08
#define SNN_AP_ISR_OFFSET       0x0C

/* AP_CTRL bit fields */
#define AP_START                BIT(0)
#define AP_DONE                 BIT(1)
#define AP_IDLE                 BIT(2)
#define AP_READY                BIT(3)
#define AP_AUTO_RESTART          BIT(7)
#define AP_GIE_ENABLE            BIT(0)

/* AP_IER bit fields */
#define AP_IER_DONE              BIT(0)
#define AP_IER_READY             BIT(1)

/* AP_ISR bit fields */
#define AP_ISR_DONE              BIT(0)
#define AP_ISR_READY             BIT(1)

/* Control register (0x10) */
#define SNN_CTRL_OFFSET         0x10
#define SNN_CTRL_ENABLE         BIT(0)   /* SNN enable */
#define SNN_CTRL_LEARNING_EN    BIT(1)   /* R-STDP learning enable */
#define SNN_CTRL_CLEAR_COUNTERS BIT(2)   /* Clear spike/weight counters */
#define SNN_CTRL_WEIGHT_READ    BIT(3)   /* Read weights via AXI-Stream */
#define SNN_CTRL_APPLY_REWARD   BIT(4)   /* Apply R-STDP reward */
#define SNN_CTRL_RESET          BIT(5)   /* Software reset */
#define SNN_CTRL_WEIGHT_LOAD    BIT(6)   /* Load weights via AXI-Stream */
#define SNN_CTRL_ENCODER_EN     BIT(7)   /* Enable temporal encoder */

/* Config register (0x18) */
#define SNN_CONFIG_OFFSET       0x18

/* Mode register (0x20) */
#define SNN_MODE_OFFSET         0x20
#define SNN_MODE_OP_MASK        GENMASK(1, 0)   /* bits[1:0] operating mode */
#define SNN_MODE_CHECKPOINT     BIT(2)           /* bit[2] checkpoint mode */
#define SNN_MODE_STDP_ACTIVE    BIT(3)           /* bit[3] STDP active */

/* Time steps register (0x28) */
#define SNN_TIMESTEPS_OFFSET    0x28

/* Learning parameters (0x30 - 0x40, 144 bits) */
#define SNN_LEARNING_BASE       0x30
#define SNN_LEARNING_SIZE       5   /* 5 x 32-bit words = 160 bits, 144 used */

/* Encoder configuration (0x48 - 0x58, 144 bits) */
#define SNN_ENCODER_BASE        0x48
#define SNN_ENCODER_SIZE        5   /* 5 x 32-bit words = 160 bits, 144 used */
#define SNN_ENC_TYPE_MASK       GENMASK(3, 0)
#define SNN_ENC_TWO_NEURON      BIT(8)
#define SNN_ENC_BASELINE_SHIFT  8
#define SNN_ENC_BASELINE_MASK   GENMASK(15, 8)
#define SNN_ENC_RATE_SCALE_SHIFT 16
#define SNN_ENC_LATENCY_WIN_SHIFT 32
#define SNN_ENC_DELTA_THRESH_SHIFT 48
#define SNN_ENC_DELTA_DECAY_SHIFT 64
#define SNN_ENC_NUM_CHANNELS_SHIFT 80
#define SNN_ENC_DEF_WEIGHT_SHIFT 96

/* Read-only status registers */
#define SNN_STATUS_OFFSET       0x60
#define SNN_STATUS_VALID        BIT(0)

#define SNN_SPIKE_COUNT_OFFSET  0x70
#define SNN_SPIKE_COUNT_VALID   BIT(0)

#define SNN_WEIGHT_SUM_OFFSET   0x80
#define SNN_WEIGHT_SUM_VALID    BIT(0)

#define SNN_VERSION_OFFSET      0x90
#define SNN_VERSION_VALID       BIT(0)

/* Reward signal (0xA0) */
#define SNN_REWARD_OFFSET       0xA0

/* Interrupt: SPI 89, level-high */
#define SNN_IRQ_NUM             89

/* ========================================================================
 * IOCTL Interface
 * ======================================================================== */

#define SNN_MAGIC 's'

/* Register access */
#define SNN_IOCTL_REG_READ      _IOWR(SNN_MAGIC, 1, struct snn_reg_io)
#define SNN_IOCTL_REG_WRITE     _IOW(SNN_MAGIC, 2, struct snn_reg_io)

/* Block register access */
#define SNN_IOCTL_REG_READ_BURST  _IOWR(SNN_MAGIC, 3, struct snn_reg_burst)
#define SNN_IOCTL_REG_WRITE_BURST _IOW(SNN_MAGIC, 4, struct snn_reg_burst)

/* SNN control helpers */
#define SNN_IOCTL_ENABLE        _IO(SNN_MAGIC, 5)
#define SNN_IOCTL_DISABLE       _IO(SNN_MAGIC, 6)
#define SNN_IOCTL_RESET         _IO(SNN_MAGIC, 7)
#define SNN_IOCTL_WAIT_DONE     _IO(SNN_MAGIC, 8)

/* Status query */
#define SNN_IOCTL_GET_STATUS    _IOR(SNN_MAGIC, 9, struct snn_status)

/* IRQ management (deferred from open) */
#define SNN_IOCTL_REGISTER_IRQ  _IO(SNN_MAGIC, 10)
#define SNN_IOCTL_FREE_IRQ      _IO(SNN_MAGIC, 11)

/* ========================================================================
 * Data Structures
 * ======================================================================== */

struct snn_reg_io {
    __u32 offset;       /* Register offset from base */
    __u32 value;        /* Register value */
};

struct snn_reg_burst {
    __u32 base_offset;  /* Starting register offset */
    __u32 count;        /* Number of 32-bit registers */
    __u32 *values;      /* Array of register values */
};

struct snn_status {
    __u32 ap_ctrl;      /* AP control register value */
    __u32 status;       /* Status register value */
    __u32 spike_count;  /* Spike count register value */
    __u32 weight_sum;   /* Weight sum register value */
    __u32 version;      /* Version register value */
    __u8  busy;         /* SNN busy flag */
    __u8  ready;        /* SNN ready flag */
    __u8  idle;         /* SNN idle flag */
    __u8  done;         /* SNN done flag */
};

#endif /* _SNN_DRIVER_H_ */
