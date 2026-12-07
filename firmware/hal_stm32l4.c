/* HAL for the STM32L432KC, register level (CMSIS headers only).
 *
 * Pins (my planned wiring, see docs/hardware.md):
 *   USART1  PA9 TX / PA10 RX   SIM7080G, 115200 baud
 *   LPUART1 PA2 TX / PA3 RX    GNSS module, 9600 baud
 *   PB0     GNSS load switch enable (high = on)
 *   PB1     modem PWRKEY through an NPN transistor (high = key pressed)
 *   PA0     accelerometer INT1 (rising edge, EXTI0)
 *   PA4     battery voltage through a 1:2 divider (ADC1 channel 9)
 *   PB3     divider enable, so the divider draws no current in sleep
 *
 * Clock: MSI 4 MHz after reset, kept as it is. That is fast enough for
 * the UARTs and the parser, and the run current stays low.
 * Sleep: Stop 2 with LPTIM1 (LSI, 1 kHz ticks) as wake-up timer, the EXTI
 * line of the accelerometer can end it early. SysTick stops in Stop 2,
 * so the slept time is added to the millisecond counter afterwards.
 *
 * Not yet tested on hardware: the code builds in CI, the logic above it is
 * tested on the PC (tests/ and tools/run_e2e.sh).
 */
#include "hal.h"
#include "stm32l4xx.h"

#include <stddef.h>

#define RX_SIZE 512

typedef struct {
    volatile uint8_t buf[RX_SIZE];
    volatile uint16_t head, tail;
    volatile uint32_t overruns;
} ring;

static ring rx[2];
static volatile uint32_t ms_ticks;
static volatile bool motion_flag;

/* ------------------------------------------------------------ clock and tick */

void SysTick_Handler(void) { ms_ticks++; }

uint32_t hal_ms(void) { return ms_ticks; }

static void delay_us(uint32_t us)
{
    /* 4 MHz: about 4 cycles per loop pass with -O2, good enough for ADC settling */
    for (volatile uint32_t i = 0; i < us; i++) {}
}

/* ------------------------------------------------------------ UARTs */

static void ring_put(ring *r, uint8_t b)
{
    uint16_t next = (uint16_t)((r->head + 1) % RX_SIZE);
    if (next == r->tail) {
        r->overruns++;    /* full: drop the byte, the parser recovers at the next line */
        return;
    }
    r->buf[r->head] = b;
    r->head = next;
}

void USART1_IRQHandler(void)
{
    uint32_t isr = USART1->ISR;
    if (isr & USART_ISR_ORE)
        USART1->ICR = USART_ICR_ORECF;
    if (isr & USART_ISR_RXNE)
        ring_put(&rx[PORT_MODEM], (uint8_t)USART1->RDR);
}

void LPUART1_IRQHandler(void)
{
    uint32_t isr = LPUART1->ISR;
    if (isr & USART_ISR_ORE)
        LPUART1->ICR = USART_ICR_ORECF;
    if (isr & USART_ISR_RXNE)
        ring_put(&rx[PORT_GNSS], (uint8_t)LPUART1->RDR);
}

int hal_uart_read(int port, uint8_t *buf, int max)
{
    ring *r = &rx[port];
    int n = 0;
    while (n < max && r->tail != r->head) {
        buf[n++] = r->buf[r->tail];
        r->tail = (uint16_t)((r->tail + 1) % RX_SIZE);
    }
    return n;
}

void hal_uart_write(int port, const uint8_t *buf, int len)
{
    USART_TypeDef *u = port == PORT_MODEM ? USART1 : LPUART1;
    for (int i = 0; i < len; i++) {
        while (!(u->ISR & USART_ISR_TXE)) {}
        u->TDR = buf[i];
    }
    while (!(u->ISR & USART_ISR_TC)) {}
}

/* ------------------------------------------------------------ GPIO helpers */

static void pin_mode(GPIO_TypeDef *g, int pin, uint32_t mode, uint32_t af)
{
    g->MODER = (g->MODER & ~(3u << (2 * pin))) | (mode << (2 * pin));
    if (mode == 2u) {
        volatile uint32_t *afr = &g->AFR[pin >> 3];
        *afr = (*afr & ~(0xFu << (4 * (pin & 7)))) | (af << (4 * (pin & 7)));
    }
}

static void pin_set(GPIO_TypeDef *g, int pin, bool on)
{
    g->BSRR = on ? (1u << pin) : (1u << (pin + 16));
}

void hal_gnss_power(bool on) { pin_set(GPIOB, 0, on); }
void hal_modem_pwrkey(bool pressed) { pin_set(GPIOB, 1, pressed); }

/* ------------------------------------------------------------ battery ADC */

static void adc_init(void)
{
    RCC->AHB2ENR |= RCC_AHB2ENR_ADCEN;
    RCC->CCIPR |= 3u << RCC_CCIPR_ADCSEL_Pos;          /* system clock */
    ADC1_COMMON->CCR = (ADC1_COMMON->CCR & ~ADC_CCR_CKMODE) | ADC_CCR_CKMODE_0; /* HCLK/1 */
    ADC1->CR &= ~ADC_CR_DEEPPWD;
    ADC1->CR |= ADC_CR_ADVREGEN;
    delay_us(40);                                        /* regulator start-up, 20 us in the datasheet */
    ADC1->CR |= ADC_CR_ADCAL;
    while (ADC1->CR & ADC_CR_ADCAL) {}
    ADC1->SMPR1 = 5u << ADC_SMPR1_SMP9_Pos;              /* 92.5 cycles: high source impedance */
    ADC1->SQR1 = 9u << ADC_SQR1_SQ1_Pos;                 /* one conversion, channel 9 (PA4) */
}

uint16_t hal_battery_mv(void)
{
    pin_set(GPIOB, 3, true);                             /* divider on */
    delay_us(200);
    ADC1->ISR = ADC_ISR_ADRDY;
    ADC1->CR |= ADC_CR_ADEN;
    while (!(ADC1->ISR & ADC_ISR_ADRDY)) {}
    ADC1->CR |= ADC_CR_ADSTART;
    while (!(ADC1->ISR & ADC_ISR_EOC)) {}
    uint32_t raw = ADC1->DR;
    ADC1->CR |= ADC_CR_ADDIS;
    pin_set(GPIOB, 3, false);
    /* 3.3 V reference, 12 bit, divider 1:2 */
    return (uint16_t)(raw * 3300u * 2u / 4095u);
}

/* ------------------------------------------------------------ motion */

void EXTI0_IRQHandler(void)
{
    EXTI->PR1 = EXTI_PR1_PIF0;
    motion_flag = true;
}

bool hal_motion(void)
{
    __disable_irq();
    bool m = motion_flag;
    motion_flag = false;
    __enable_irq();
    return m;
}

/* ------------------------------------------------------------ sleep */

void LPTIM1_IRQHandler(void)
{
    LPTIM1->ICR = LPTIM_ICR_ARRMCF;
}

/* LPTIM counter can be read safely only by two equal reads in a row */
static uint16_t lptim_count(void)
{
    uint16_t a, b;
    do {
        a = (uint16_t)LPTIM1->CNT;
        b = (uint16_t)LPTIM1->CNT;
    } while (a != b);
    return a;
}

void hal_sleep_ms(uint32_t ms, bool wake_on_motion)
{
    while (ms > 0) {
        uint32_t chunk = ms > 60000u ? 60000u : ms;     /* 16-bit timer at 1 kHz */
        if (chunk < 2) {
            uint32_t end = ms_ticks + chunk;
            while ((int32_t)(ms_ticks - end) < 0) {}
            return;
        }
        if (wake_on_motion) EXTI->IMR1 |= EXTI_IMR1_IM0;
        else EXTI->IMR1 &= ~EXTI_IMR1_IM0;

        LPTIM1->CR = LPTIM_CR_ENABLE;
        LPTIM1->ICR = LPTIM_ICR_ARRMCF | LPTIM_ICR_ARROKCF;
        LPTIM1->ARR = chunk - 1u;
        while (!(LPTIM1->ISR & LPTIM_ISR_ARROK)) {}
        LPTIM1->CR |= LPTIM_CR_SNGSTRT;

        SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;
        PWR->CR1 = (PWR->CR1 & ~PWR_CR1_LPMS) | PWR_CR1_LPMS_STOP2;
        SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;
        __DSB();
        __WFI();
        SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk;

        uint32_t slept = (uint32_t)lptim_count() + 1u;
        bool by_timer = (LPTIM1->ISR & LPTIM_ISR_ARRM) != 0 || slept >= chunk;
        if (by_timer)
            slept = chunk;
        LPTIM1->CR = 0;
        ms_ticks += slept;                       /* SysTick did not run in Stop 2 */
        SysTick->CTRL |= SysTick_CTRL_ENABLE_Msk;
        EXTI->IMR1 |= EXTI_IMR1_IM0;             /* always latch motion while awake */

        ms -= slept < ms ? slept : ms;
        if (!by_timer && wake_on_motion && motion_flag)
            return;
    }
}

void hal_log(const char *msg) { (void)msg; /* no debug UART on the board, see docs */ }

/* ------------------------------------------------------------ init */

static void uart_init(USART_TypeDef *u, uint32_t brr)
{
    u->CR1 = 0;
    u->BRR = brr;
    u->CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE | USART_CR1_UE;
}

void hal_init(void)
{
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOAEN | RCC_AHB2ENR_GPIOBEN;
    RCC->APB2ENR |= RCC_APB2ENR_USART1EN | RCC_APB2ENR_SYSCFGEN;
    RCC->APB1ENR1 |= RCC_APB1ENR1_PWREN | RCC_APB1ENR1_LPTIM1EN;
    RCC->APB1ENR2 |= RCC_APB1ENR2_LPUART1EN;

    /* LSI for LPTIM1 */
    RCC->CSR |= RCC_CSR_LSION;
    while (!(RCC->CSR & RCC_CSR_LSIRDY)) {}
    RCC->CCIPR = (RCC->CCIPR & ~RCC_CCIPR_LPTIM1SEL) | RCC_CCIPR_LPTIM1SEL_0; /* LSI */
    LPTIM1->CFGR = 5u << LPTIM_CFGR_PRESC_Pos;           /* 32 kHz / 32 = 1 kHz */
    LPTIM1->IER = LPTIM_IER_ARRMIE;                      /* must be set while disabled */
    NVIC_EnableIRQ(LPTIM1_IRQn);

    /* outputs: GNSS switch off, PWRKEY released, divider off */
    pin_set(GPIOB, 0, false);
    pin_set(GPIOB, 1, false);
    pin_set(GPIOB, 3, false);
    pin_mode(GPIOB, 0, 1u, 0);
    pin_mode(GPIOB, 1, 1u, 0);
    pin_mode(GPIOB, 3, 1u, 0);
    pin_mode(GPIOA, 4, 3u, 0);                           /* analog */

    /* USART1 on PA9/PA10 (AF7), LPUART1 on PA2/PA3 (AF8) */
    pin_mode(GPIOA, 9, 2u, 7u);
    pin_mode(GPIOA, 10, 2u, 7u);
    pin_mode(GPIOA, 2, 2u, 8u);
    pin_mode(GPIOA, 3, 2u, 8u);
    uart_init(USART1, 4000000u / 115200u);               /* 35: 0.8 % error */
    uart_init(LPUART1, (uint32_t)(256ull * 4000000u / 9600u));
    NVIC_EnableIRQ(USART1_IRQn);
    NVIC_EnableIRQ(LPUART1_IRQn);

    /* accelerometer interrupt on PA0, rising edge */
    pin_mode(GPIOA, 0, 0u, 0);
    SYSCFG->EXTICR[0] &= ~SYSCFG_EXTICR1_EXTI0;          /* port A */
    EXTI->RTSR1 |= EXTI_RTSR1_RT0;
    EXTI->IMR1 |= EXTI_IMR1_IM0;
    NVIC_EnableIRQ(EXTI0_IRQn);

    adc_init();
    SysTick_Config(SystemCoreClock / 1000u);
}
