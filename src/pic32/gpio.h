/*
 * PIC32MX270F256B I/O port register layout.
 *
 * Every I/O port register has CLR, SET and INV aliases at +0x4, +0x8 and
 * +0xC. Ports A and B are the only ones used on the Wombat.
 */

#ifndef PIC32_GPIO_H
#define PIC32_GPIO_H

#include <stdint.h>

typedef struct {
    volatile uint32_t ansel;     /* 0x00: analog select */
    volatile uint32_t anselclr;
    volatile uint32_t anselset;
    volatile uint32_t anselinv;
    volatile uint32_t tris;      /* 0x10: 1 = input, 0 = output */
    volatile uint32_t trisclr;
    volatile uint32_t trisset;
    volatile uint32_t trisinv;
    volatile uint32_t port;      /* 0x20: pin state */
    volatile uint32_t portclr;
    volatile uint32_t portset;
    volatile uint32_t portinv;
    volatile uint32_t lat;       /* 0x30: output latch */
    volatile uint32_t latclr;
    volatile uint32_t latset;
    volatile uint32_t latinv;
    volatile uint32_t odc;       /* 0x40: open-drain */
    volatile uint32_t odcclr;
    volatile uint32_t odcset;
    volatile uint32_t odcinv;
    volatile uint32_t cnpu;      /* 0x50: change-notification pull-up */
    volatile uint32_t cnpuclr;
    volatile uint32_t cnpuset;
    volatile uint32_t cnpuinv;
    volatile uint32_t cnpd;      /* 0x60: change-notification pull-down */
    volatile uint32_t cnpdclr;
    volatile uint32_t cnpdset;
    volatile uint32_t cnpdinv;
} gpio_port_t;

#define GPIOA ((gpio_port_t *)0xBF886000u)
#define GPIOB ((gpio_port_t *)0xBF886100u)

static inline void gpio_digital(gpio_port_t *p, uint32_t mask)
{
    p->anselclr = mask;
}

static inline void gpio_output(gpio_port_t *p, uint32_t mask)
{
    p->trisclr = mask;
}

static inline void gpio_input(gpio_port_t *p, uint32_t mask)
{
    p->trisset = mask;
}

static inline void gpio_pullup(gpio_port_t *p, uint32_t mask)
{
    p->cnpuset = mask;
}

static inline void gpio_write(gpio_port_t *p, uint32_t mask, int high)
{
    if (high)
        p->latset = mask;
    else
        p->latclr = mask;
}

static inline void gpio_toggle(gpio_port_t *p, uint32_t mask)
{
    p->latinv = mask;
}

static inline uint32_t gpio_read(const gpio_port_t *p)
{
    return p->port;
}

#endif
