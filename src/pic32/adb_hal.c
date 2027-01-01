/*
 * Real-hardware ADB transport on RA1 (bit-banged), PIC32MX270F256B.
 *
 * Timing comes from CP0 Count, which the stock firmware treats as 20 ticks
 * per microsecond (SYSCLK = 40 MHz). ADB bit cells are 100 us:
 *   '1' = low 35 us, high 65 us; '0' = low 65 us, high 35 us.
 * A host command is: attention low ~800 us, sync high ~65 us, 8 data bits
 * (MSB first), stop bit low ~70 us. Devices reply 140-260 us after the stop
 * bit (Tlt) with a start bit '1', 16 data bits, stop bit '0'.
 *
 * No interrupts are enabled in the open-wombat firmware, so adb_hal.c can
 * own the timing for one command/reply exchange without masking interrupts.
 * It never calls delay_us() (which services adb_device_poll()).
 */

#include <stdint.h>

#include "adb/adb_hal.h"
#include "adb/adb_device.h"
#include "pic32/gpio.h"

#define ADB_BIT       (1u << 1)     /* RA1 */

#define US(x)         ((uint32_t)(x) * 20u)
#define CELL_TICKS    US(100u)
#define LOW1_TICKS    US(35u)
#define LOW0_TICKS    US(65u)
#define LOW_THRESHOLD US(50u)
#define STOP_TICKS    US(70u)
#define SRQ_TICKS     US(300u)
#define TLT_TICKS     US(180u)      /* target within host 140-260 us window */

#define ATT_MIN_TICKS   US(300u)    /* shorter low is not an attention */
#define RESET_MIN_TICKS US(2400u)   /* >= 2.4 ms low is ADB Global Reset */
#define RESET_MAX_TICKS US(25000u)  /* safety cap if line is held low */
#define SYNC_MAX_TICKS  US(400u)
#define LOW_MAX_TICKS US(160u)      /* a bit/start/stop low must end by here */
#define NEXT_LOW_TICKS US(200u)     /* high gap before next bit/stop low */

static uint32_t t_stop_rise;

static inline uint32_t ticks(void)
{
    uint32_t v;
    __asm__ volatile("mfc0 %0, $9" : "=r"(v));
    return v;
}

static inline int line_high(void)
{
    return (GPIOA->port & ADB_BIT) != 0;
}

static inline void line_low(void)
{
    GPIOA->latclr = ADB_BIT;
    GPIOA->trisclr = ADB_BIT;
}

static inline void line_release(void)
{
    GPIOA->trisset = ADB_BIT;
}

static void wait_until(uint32_t when)
{
    while ((int32_t)(ticks() - when) < 0) {
    }
}

/* Wait until the line is low; returns 0 on timeout. */
static int wait_low(uint32_t timeout)
{
    uint32_t t0 = ticks();

    while (line_high()) {
        if ((uint32_t)(ticks() - t0) > timeout)
            return 0;
    }
    return 1;
}

/* The line is low at entry. Wait for it to go high and return the low time
 * (measured from t_start). Returns 0 if it stays low too long. */
static int measure_low(uint32_t t_start, uint32_t max_low, uint32_t *dur)
{
    while (!line_high()) {
        if ((uint32_t)(ticks() - t_start) > max_low)
            return 0;
    }
    *dur = ticks() - t_start;
    return 1;
}

void adb_hal_init(void)
{
    gpio_digital(GPIOA, ADB_BIT);
    GPIOA->latclr = ADB_BIT;
    GPIOA->trisset = ADB_BIT;   /* released (input, external pull-up) */
    t_stop_rise = ticks();
}

int adb_hal_recv_command(uint8_t *cmd)
{
    if (line_high())
        return 0;

    /* Attention low time (~800 us) or Global Reset (>= 3 ms low). */
    uint32_t t0 = ticks();
    uint32_t dur;

    if (!measure_low(t0, RESET_MIN_TICKS, &dur)) {
        /* Line stayed low >= 2.4 ms: ADB Global Reset (SendReset). Wait for
         * release (with a safety cap) and report SendReset (0x00). */
        (void)measure_low(t0, RESET_MAX_TICKS, &dur);
        t_stop_rise = ticks();
        *cmd = 0x00u;
        return 1;
    }
    if (dur < ATT_MIN_TICKS)
        return 0;

    /* Sync high, then the first command bit starts with a low. */
    if (!wait_low(SYNC_MAX_TICKS))
        return 0;

    uint8_t value = 0;
    for (int i = 0; i < 8; i++) {
        uint32_t ts = ticks();
        if (!measure_low(ts, LOW_MAX_TICKS, &dur))
            return 0;
        uint8_t bit = (dur < LOW_THRESHOLD) ? 1 : 0;
        value = (uint8_t)((value << 1) | bit);
        if (i < 7) {
            if (!wait_low(NEXT_LOW_TICKS))
                return 0;
        }
    }

    /* Stop bit of the command. */
    if (!wait_low(NEXT_LOW_TICKS))
        return 0;
    uint32_t stop_start = ticks();

    if (adb_device_srq_wanted(value)) {
        /* Extend the stop bit low to 300 us to request service. */
        line_low();
        wait_until(stop_start + SRQ_TICKS);
        line_release();
        t_stop_rise = ticks();
    } else {
        if (!measure_low(stop_start, LOW_MAX_TICKS, &dur))
            return 0;
        t_stop_rise = ticks();
    }

    *cmd = value;
    return 1;
}

int adb_hal_recv_data(uint8_t *buf, int len)
{
    uint32_t dur;

    if (len <= 0 || len > 8)
        return 0;

    /* Host start bit ('1') arrives after Tlt. */
    if (!wait_low(US(600u)))
        return 0;
    uint32_t ts = ticks();
    if (!measure_low(ts, LOW_MAX_TICKS, &dur) || dur >= LOW_THRESHOLD)
        return 0;

    for (int i = 0; i < len; i++)
        buf[i] = 0;

    /* Receive up to len bytes + trailing stop bit ('0'). Accepting variable
     * 2..len byte packets avoids deadlocking when host and device disagree
     * on v2 (2-byte) vs v3 (8-byte) Listen length. */
    int max_bits = len * 8 + 1;
    int bits = 0;
    uint8_t raw[9] = {0};

    while (bits < max_bits) {
        if (!wait_low(NEXT_LOW_TICKS))
            break;
        ts = ticks();
        if (!measure_low(ts, LOW_MAX_TICKS, &dur))
            return 0;
        uint8_t bit = (dur < LOW_THRESHOLD) ? 1 : 0;
        raw[bits / 8] = (uint8_t)((raw[bits / 8] << 1) | bit);
        bits++;
    }

    /* Strip the trailing stop bit ('0') and require 2..len whole bytes. */
    if (bits < 17 || ((bits - 1) & 7) != 0)
        return 0;
    int nbytes = (bits - 1) / 8;
    for (int i = 0; i < nbytes; i++)
        buf[i] = raw[i];
    return nbytes;
}

static void send_bit_at(uint32_t at, int bit)
{
    wait_until(at);
    line_low();
    wait_until(at + (bit ? LOW1_TICKS : LOW0_TICKS));
    line_release();
}

void adb_hal_send_data(const uint8_t *buf, int len)
{
    uint32_t t = t_stop_rise + TLT_TICKS;

    /* Start bit is a '1'. */
    send_bit_at(t, 1);
    t += CELL_TICKS;

    for (int i = 0; i < len; i++) {
        for (int bit = 7; bit >= 0; bit--) {
            send_bit_at(t, (buf[i] >> bit) & 1);
            t += CELL_TICKS;
        }
    }

    /* Stop bit is a '0' low for ~70 us. */
    wait_until(t);
    line_low();
    wait_until(t + STOP_TICKS);
    line_release();
}
