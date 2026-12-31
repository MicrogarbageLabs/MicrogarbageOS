/* ============================================================
 *  board.c — see board.h. Also the platform layer's clock and sleep
 *  (vm/host_platform.h): SysTick counts milliseconds. These replace
 *  platform_stub.c's weak versions when the library is linked.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#include "board.h"
#include "clock.h"
#include "h745.h"
#include "rtt.h"
#include "usb_cdc.h"
#include "vm/host_platform.h"
#include "vm/presched.h"

#include <stdint.h>

void SysTick_Handler(void);

/* Typed bytes: the interrupt writes rx_head, the program reads rx_tail. */
static uint8_t           g_rx[256];
static volatile uint32_t g_rx_head, g_rx_tail;

/* Bytes to send: the program writes tx_head, the interrupt reads tx_tail. */
static uint8_t           g_tx[2048];
static volatile uint32_t g_tx_head, g_tx_tail;

static volatile uint32_t g_ms;
static ClockInfo         g_clock;

static const struct { int port, pin; } k_leds[] = {
    [LED_GREEN]  = { PORT_B, 0 },
    [LED_YELLOW] = { PORT_E, 1 },
    [LED_RED]    = { PORT_B, 14 },
};

static void gpio_mode(int port, int pin, uint32_t mode) {
    uint32_t m = GPIO_MODER(port);
    m &= ~(3u << (pin * 2));
    m |= mode << (pin * 2);
    GPIO_MODER(port) = m;
}

void board_pin_af(int port, int pin, uint32_t af) {
    volatile uint32_t *afr = pin < 8 ? &GPIO_AFRL(port) : &GPIO_AFRH(port);
    int shift = (pin & 7) * 4;
    *afr = (*afr & ~(0xFu << shift)) | (af << shift);
    GPIO_OSPEEDR(port) |= 2u << (pin * 2);  /* high speed */
    gpio_mode(port, pin, GPIO_MODE_AF);
}

static void leds_init(void) {
    for (int i = 0; i < 3; i++) {
        board_led(i, 0);
        gpio_mode(k_leds[i].port, k_leds[i].pin, GPIO_MODE_OUTPUT);
    }
}

void board_led(int led, int on) {
    uint32_t bit = 1u << k_leds[led].pin;
    GPIO_BSRR(k_leds[led].port) = on ? bit : bit << 16;
}

void board_led_toggle(int led) {
    board_led(led, !(GPIO_ODR(k_leds[led].port) & (1u << k_leds[led].pin)));
}

static void uart_init(void) {
    RCC_APB1LENR |= RCC_APB1LENR_USART3EN;
    (void)RCC_APB1LENR;                    /* let the enable land */
    board_pin_af(PORT_D, 8, 7);            /* AF7: USART3 TX */
    board_pin_af(PORT_D, 9, 7);            /*      USART3 RX */
    /* Its kernel clock is APB1's. */
    USART3_BRR = (g_clock.apb_hz + 115200u / 2) / 115200u;
    USART3_CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE | USART_CR1_UE;
    NVIC_ISER(USART3_IRQ / 32u) = 1u << (USART3_IRQ % 32u);
}

void USART3_IRQHandler(void) {
    uint32_t isr = USART3_ISR;
    if (isr & USART_ISR_ORE) USART3_ICR = USART_ISR_ORE;   /* bytes lost; carry on */
    if (isr & USART_ISR_RXNE) {
        uint8_t  c = (uint8_t)USART3_RDR;  /* reading it clears RXNE */
        uint32_t next = (g_rx_head + 1u) % sizeof g_rx;
        if (next != g_rx_tail) {           /* full: drop it */
            g_rx[g_rx_head] = c;
            g_rx_head = next;
        }
    }
    if ((isr & USART_ISR_TXE) && (USART3_CR1 & USART_CR1_TXEIE)) {
        uint32_t tail = g_tx_tail;
        if (tail == g_tx_head) {
            USART3_CR1 &= ~USART_CR1_TXEIE;    /* nothing left */
        } else {
            USART3_TDR = g_tx[tail];
            g_tx_tail = (tail + 1u) % sizeof g_tx;
        }
    }
}

size_t board_uart_room(void) {
    return (g_tx_tail + sizeof g_tx - g_tx_head - 1u) % sizeof g_tx;
}

static PreMutex g_uart_mutex = PRE_MUTEX_INIT;

void board_uart_write(const char *data, size_t len) {
    pre_mutex_lock(&g_uart_mutex);
    for (size_t i = 0; i < len; i++) {
        while (!board_uart_room()) board_pause();
        uint32_t head = g_tx_head;
        g_tx[head] = (uint8_t)data[i];
        g_tx_head = (head + 1u) % sizeof g_tx;
        /* The interrupt clears this bit too. */
        __asm__ volatile("cpsid i" ::: "memory");
        USART3_CR1 |= USART_CR1_TXEIE;
        __asm__ volatile("cpsie i" ::: "memory");
    }
    pre_mutex_unlock(&g_uart_mutex);
}

int board_uart_getc(void) {
    uint32_t tail = g_rx_tail;
    if (tail == g_rx_head) return -1;
    int c = g_rx[tail];
    g_rx_tail = (tail + 1u) % sizeof g_rx;
    return c;
}

static unsigned g_to = CONSOLE_UART;
void board_console_to(unsigned consoles) { g_to = consoles; }

/* The USB ports and the UART get \r\n for each \n, as terminals want; RTT gets
 * the bytes as they are. */
static void uart_write(unsigned port, const char *data, size_t len) { (void)port; board_uart_write(data, len); }

static void with_returns(void (*write)(unsigned, const char *, size_t), unsigned port, const char *data, size_t len) {
    size_t start = 0;
    for (size_t i = 0; i < len; i++) {
        if (data[i] != '\n') continue;
        write(port, data + start, i - start);
        write(port, "\r\n", 2);
        start = i + 1;
    }
    write(port, data + start, len - start);
}

void board_console_write(const char *data, size_t len) {
    rtt_write(data, len);
    for (unsigned p = 0; p < USB_PORTS; p++)
        if (g_to & CONSOLE_USB << p) with_returns(usb_cdc_write, p, data, len);
    if (g_to & CONSOLE_UART) with_returns(uart_write, 0, data, len);
}

void board_init(void) {
    DBGMCU_CR |= DBGMCU_CR_KEEP_DEBUG;     /* the main loop sleeps in WFI */
    g_clock = clock_init();
    RCC_AHB4ENR |= (1u << PORT_B) | (1u << PORT_D) | (1u << PORT_E);
    (void)RCC_AHB4ENR;
    leds_init();
    rtt_init();
    uart_init();
    SYST_RVR = g_clock.sys_hz / 1000u - 1u; /* 1 ms */
    SYST_CVR = 0;
    SYST_CSR = 7;                          /* the core's clock, interrupt, on */
}

const ClockInfo *board_clock(void) {
    return &g_clock;
}

void board_fault_blink(void) {
    RCC_AHB4ENR |= 1u << PORT_B;
    (void)RCC_AHB4ENR;
    gpio_mode(PORT_B, 14, GPIO_MODE_OUTPUT);
    for (;;) {
        GPIO_ODR(PORT_B) ^= 1u << 14;
        for (volatile uint32_t i = 0; i < 800000u; i++) {}
    }
}

static volatile uint32_t g_tick_at;        /* DWT_CYCCNT at the tick */
static uint32_t g_late_sum, g_late_count, g_late_most;

void SysTick_Handler(void) {
    g_tick_at = DWT_CYCCNT;
    g_ms++;
    presched_tick();
}

void board_pause(void) {
    if (presched_self_id() < 0) {          /* before the tasks: the tick wakes it */
        __asm__ volatile("wfi");
        return;
    }
    presched_sleep(presched_create(0), 1);
    const uint32_t late = DWT_CYCCNT - g_tick_at;
    g_late_sum += late;
    g_late_count++;
    if (late > g_late_most) g_late_most = late;
}

void board_pause_late(uint32_t *mean, uint32_t *most) {
    *mean = g_late_count ? g_late_sum / g_late_count : 0;
    *most = g_late_most;
    g_late_sum = g_late_count = g_late_most = 0;
}

void presched_stack_overflow(int id) {
    static const char k_what[] = "\nA task's stack overflowed: task ";
    __asm__ volatile("cpsid i");
    rtt_write(k_what, sizeof k_what - 1);
    char digits[3] = { (char)('0' + id / 10), (char)('0' + id % 10), '\n' };
    rtt_write(digits, sizeof digits);
    board_fault_blink();
}

/* ---- The platform layer (vm/host_platform.h) ------------------------- */

uint32_t host_platform_monotonic_ms(void *userdata) {
    (void)userdata;
    return g_ms;
}

void host_platform_sleep_ms(unsigned ms) {
    uint32_t start = g_ms;
    while (g_ms - start < ms) board_pause();
}
