/*
 * PIC32MX270F256B USB OTG registers (datasheet DS60001168L section 10).
 * Addresses are the uncached virtual addresses (physical + 0xBF800000).
 */

#ifndef PIC32_USB_REGS_H
#define PIC32_USB_REGS_H

#include <stdint.h>

#define U1OTGIR   (*(volatile uint32_t *)0xBF885040u)
#define U1OTGIE   (*(volatile uint32_t *)0xBF885050u)
#define U1OTGSTAT (*(volatile uint32_t *)0xBF885060u)
#define U1OTGCON  (*(volatile uint32_t *)0xBF885070u)
#define U1PWRC    (*(volatile uint32_t *)0xBF885080u)

#define U1IR      (*(volatile uint32_t *)0xBF885200u)
#define U1IE      (*(volatile uint32_t *)0xBF885210u)
#define U1EIR     (*(volatile uint32_t *)0xBF885220u)
#define U1EIE     (*(volatile uint32_t *)0xBF885230u)
#define U1STAT    (*(volatile uint32_t *)0xBF885240u)
#define U1CON     (*(volatile uint32_t *)0xBF885250u)
#define U1ADDR    (*(volatile uint32_t *)0xBF885260u)
#define U1BDTP1   (*(volatile uint32_t *)0xBF885270u)
#define U1FRML    (*(volatile uint32_t *)0xBF885280u)
#define U1FRMH    (*(volatile uint32_t *)0xBF885290u)
#define U1TOK     (*(volatile uint32_t *)0xBF8852A0u)
#define U1SOF     (*(volatile uint32_t *)0xBF8852B0u)
#define U1BDTP2   (*(volatile uint32_t *)0xBF8852C0u)
#define U1BDTP3   (*(volatile uint32_t *)0xBF8852D0u)
#define U1CNFG1   (*(volatile uint32_t *)0xBF8852E0u)

/* U1EPn = U1EP0 + 0x10 * n */
#define U1EP0     (*(volatile uint32_t *)0xBF885300u)

/* U1OTGIR / U1OTGIE */
#define OTG_INT_VBUSVD  (1u << 0)
#define OTG_INT_SESEND  (1u << 2)
#define OTG_INT_SESVD   (1u << 3)
#define OTG_INT_ACTV    (1u << 4)
#define OTG_INT_LSTATE  (1u << 5)
#define OTG_INT_T1MSEC  (1u << 6)
#define OTG_INT_ID      (1u << 7)

/* U1OTGSTAT */
#define OTG_STAT_VBUSVD (1u << 0)
#define OTG_STAT_SESEND (1u << 2)
#define OTG_STAT_SESVD  (1u << 3)
#define OTG_STAT_LSTATE (1u << 5)
#define OTG_STAT_ID     (1u << 7)

/* U1OTGCON */
#define OTG_CON_VBUSDIS (1u << 0)
#define OTG_CON_VBUSCHG (1u << 1)
#define OTG_CON_OTGEN   (1u << 2)
#define OTG_CON_VBUSON  (1u << 3)
#define OTG_CON_DMPULDWN (1u << 4)
#define OTG_CON_DPPULDWN (1u << 5)
#define OTG_CON_DMPULUP (1u << 6)
#define OTG_CON_DPPULUP (1u << 7)

/* U1PWRC */
#define PWRC_USBPWR   (1u << 0)
#define PWRC_USUSPEND (1u << 1)
#define PWRC_USBBUSY  (1u << 3)
#define PWRC_USLPGRD  (1u << 4)
#define PWRC_UACTPND  (1u << 7)

/* U1IR / U1IE */
#define INT_URST   (1u << 0)   /* device mode */
#define INT_DETACH (1u << 0)   /* host mode */
#define INT_UERR   (1u << 1)
#define INT_SOF    (1u << 2)
#define INT_TRN    (1u << 3)
#define INT_IDLE   (1u << 4)
#define INT_RESUME (1u << 5)
#define INT_ATTACH (1u << 6)
#define INT_STALL  (1u << 7)

/* U1EIR / U1EIE */
#define EINT_PID   (1u << 0)
#define EINT_CRC5  (1u << 1)
#define EINT_EOF   (1u << 1)
#define EINT_CRC16 (1u << 2)
#define EINT_DFN8  (1u << 3)
#define EINT_BTO   (1u << 4)
#define EINT_DMA   (1u << 5)
#define EINT_BMX   (1u << 6)
#define EINT_BTS   (1u << 7)

/* U1STAT */
#define STAT_PPBI   (1u << 2)
#define STAT_DIR    (1u << 3)
#define STAT_ENDPT_SHIFT 4
#define STAT_ENDPT_MASK  0xF0u

/* U1CON (host mode view) */
#define CON_SOFEN   (1u << 0)
#define CON_PPBRST  (1u << 1)
#define CON_RESUME  (1u << 2)
#define CON_HOSTEN  (1u << 3)
#define CON_USBRST  (1u << 4)
#define CON_PKTDIS  (1u << 5)
#define CON_TOKBUSY (1u << 5)
#define CON_SE0     (1u << 6)
#define CON_JSTATE  (1u << 7)

/* U1ADDR */
#define ADDR_DEV_MASK 0x7Fu
#define ADDR_LSPDEN   (1u << 7)

/* U1TOK */
#define TOK_PID_SHIFT 4
#define TOK_PID_MASK  0xF0u
#define TOK_PID_OUT   0x10u
#define TOK_PID_IN    0x90u
#define TOK_PID_SETUP 0xD0u
#define TOK_EP_MASK   0x0Fu

/* U1EPn */
#define EP_HSHK    (1u << 0)
#define EP_STALL   (1u << 1)
#define EP_TXEN    (1u << 2)
#define EP_RXEN    (1u << 3)
#define EP_CONDIS  (1u << 4)
#define EP_RETRYDIS (1u << 6)
#define EP_LSPD    (1u << 7)

/* Buffer descriptor status bits (software -> hardware) */
#define BD_BSTALL  (1u << 2)
#define BD_DTS     (1u << 3)
#define BD_NINC    (1u << 4)
#define BD_KEEP    (1u << 5)
#define BD_DATA01  (1u << 6)
#define BD_UOWN    (1u << 7)
#define BD_COUNT_SHIFT 16
#define BD_COUNT_MASK  0x03FF0000u

/* Hardware -> software PID field in the BD */
#define BD_PID_SHIFT 2
#define BD_PID_MASK  0x3Cu
#define USB_PID_OUT   0x1u
#define USB_PID_IN    0x9u
#define USB_PID_SOF   0x5u
#define USB_PID_SETUP 0xDu
#define USB_PID_DATA0 0x3u
#define USB_PID_DATA1 0xBu
#define USB_PID_ACK   0x2u
#define USB_PID_NAK   0xAu
#define USB_PID_STALL 0xEu

#endif
