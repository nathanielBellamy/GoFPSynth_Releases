/*
 * clock.c - Power supply, the 480 MHz system clock and the TIM2 microsecond counter.
 *
 * PLL1 from a 2 MHz reference: the ST-LINK's 8 MHz MCO (HSE bypass) / 4, or on
 * the fallback the 64 MHz HSI / 32. VCO = 2 MHz x 480 = 960 MHz, /2 = 480 MHz.
 *
 *   CPU (D1CPRE /1)          480 MHz
 *   AXI / AHB (HPRE /2)      240 MHz   (max 240)
 *   APB1..4 (/2 each)        120 MHz   (max 120): USART2/3/6 kernel clock
 *   APB1 timers (2 x APB1)   240 MHz   TIM2 /240 = 1 MHz
 *
 * Every divider is an integer: from the HSE the clocks are as exact as the
 * ST-LINK's crystal; 31250 baud = 120 MHz / 3840 exactly.
 * 480 MHz needs voltage scale 0 (VOS0), which needs silicon rev V (the
 * NUCLEO-H753ZI has it: DBGMCU_IDCODE REV_ID 0x2003).
 */
#include "clock.h"

#include "board.h"

#define PLL_REF_HZ 2000000u
#define PLL_N 480u
#define PLL_P 2u
#define PLL_Q 4u /* 240 MHz (output off; SPI/SDMMC later) */
#define PLL_R 2u /* 480 MHz (output off) */

#define SYSCLK_HZ (PLL_REF_HZ * PLL_N / PLL_P) /* 480 MHz */
#define PCLK_HZ (SYSCLK_HZ / 4u)                /* 120 MHz */
#define TIM_APB1_HZ (PCLK_HZ * 2u)              /* 240 MHz: APB1 prescaler != 1 doubles timers */

_Static_assert(BOARD_HSE_HZ % PLL_REF_HZ == 0 && BOARD_HSI_HZ % PLL_REF_HZ == 0, "integer DIVM");
_Static_assert(TIM_APB1_HZ % 1000000u == 0, "TIM2 must tick exactly 1 us");

/* Rough spin budget for HSE startup: ~50 ms on the 64 MHz HSI. */
#define HSE_TIMEOUT_SPINS 1000000u

static void power_init(void)
{
    /* PWR_CR3's supply bits are write-once after power-up, and the chip runs in
     * a limited mode until they're written. The H753 has no SMPS: select the
     * LDO, which is what ST's HAL_PWREx_ConfigSupply(PWR_LDO_SUPPLY) does. */
    PWR->CR3 = (PWR->CR3 & ~(PWR_CR3_SCUEN | PWR_CR3_LDOEN | PWR_CR3_BYPASS)) | PWR_CR3_LDOEN;
    while (!(PWR->CSR1 & PWR_CSR1_ACTVOSRDY)) {
    }

    /* VOS1, then VOS0 = VOS1 + the overdrive (ODEN), as RM0433 orders it. */
    PWR->D3CR |= PWR_D3CR_VOS; /* 0b11 = scale 1 */
    while (!(PWR->D3CR & PWR_D3CR_VOSRDY)) {
    }
    RCC->APB4ENR |= RCC_APB4ENR_SYSCFGEN;
    (void)RCC->APB4ENR;
    SYSCFG->PWRCR |= SYSCFG_PWRCR_ODEN;
    (void)SYSCFG->PWRCR; /* ensure the APB4 write lands before polling VOSRDY */
    while (!(PWR->D3CR & PWR_D3CR_VOSRDY)) {
    }
}

static bool hse_start(void)
{
    RCC->CR |= RCC_CR_HSEBYP; /* MCO is a clock signal, not a crystal */
    RCC->CR |= RCC_CR_HSEON;
    for (uint32_t i = 0; !(RCC->CR & RCC_CR_HSERDY); i++) {
        if (i >= HSE_TIMEOUT_SPINS) {
            RCC->CR &= ~(RCC_CR_HSEON | RCC_CR_HSEBYP);
            return false;
        }
    }
    return true;
}

static void pll_start(bool hse)
{
    /* Wait states first, while still on the 64 MHz HSI: VOS0, AXI 240 MHz = 4 WS,
     * programming delay 2 (ST's settings for 480 MHz). */
    FLASH->ACR = (FLASH->ACR & ~(FLASH_ACR_LATENCY | FLASH_ACR_WRHIGHFREQ)) | FLASH_ACR_LATENCY_4WS |
                 FLASH_ACR_WRHIGHFREQ_1;
    while ((FLASH->ACR & FLASH_ACR_LATENCY) != FLASH_ACR_LATENCY_4WS) {
    }

    /* Bus prescalers before the switch, so no bus ever runs over its maximum. */
    RCC->D1CFGR = RCC_D1CFGR_HPRE_DIV2 | RCC_D1CFGR_D1PPRE_DIV2; /* D1CPRE /1 */
    RCC->D2CFGR = RCC_D2CFGR_D2PPRE1_DIV2 | RCC_D2CFGR_D2PPRE2_DIV2;
    RCC->D3CFGR = RCC_D3CFGR_D3PPRE_DIV2;

    if (!hse) {
        RCC->CR &= ~RCC_CR_HSIDIV; /* guarantee 64 MHz (/1) for the HSI fallback */
        while (!(RCC->CR & RCC_CR_HSIRDY)) {
        }
    }
    uint32_t divm = (hse ? BOARD_HSE_HZ : BOARD_HSI_HZ) / PLL_REF_HZ;
    RCC->PLLCKSELR = (RCC->PLLCKSELR & ~(RCC_PLLCKSELR_PLLSRC | RCC_PLLCKSELR_DIVM1)) |
                     (hse ? RCC_PLLCKSELR_PLLSRC_HSE : RCC_PLLCKSELR_PLLSRC_HSI) |
                     (divm << RCC_PLLCKSELR_DIVM1_Pos);
    /* PLL1: input range 1 (2-4 MHz), wide VCO (192-960 MHz), integer mode, only P out. */
    RCC->PLLCFGR = (RCC->PLLCFGR & ~(RCC_PLLCFGR_PLL1RGE | RCC_PLLCFGR_PLL1VCOSEL | RCC_PLLCFGR_PLL1FRACEN |
                                     RCC_PLLCFGR_DIVP1EN | RCC_PLLCFGR_DIVQ1EN | RCC_PLLCFGR_DIVR1EN)) |
                   (1u << RCC_PLLCFGR_PLL1RGE_Pos) | RCC_PLLCFGR_DIVP1EN;
    RCC->PLL1DIVR = ((PLL_N - 1u) << RCC_PLL1DIVR_N1_Pos) | ((PLL_P - 1u) << RCC_PLL1DIVR_P1_Pos) |
                    ((PLL_Q - 1u) << RCC_PLL1DIVR_Q1_Pos) | ((PLL_R - 1u) << RCC_PLL1DIVR_R1_Pos);
    RCC->CR |= RCC_CR_PLL1ON;
    while (!(RCC->CR & RCC_CR_PLL1RDY)) {
    }

    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL1;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL1) {
    }
}

static void us_timer_init(void)
{
    RCC->APB1LENR |= RCC_APB1LENR_TIM2EN;
    (void)RCC->APB1LENR; /* let the enable land before touching TIM2 */
    TIM2->CR1 = 0;
    TIM2->PSC = TIM_APB1_HZ / 1000000u - 1u;
    TIM2->ARR = 0xFFFFFFFFu;
    TIM2->CNT = 0;
    TIM2->EGR = TIM_EGR_UG; /* load PSC now */
    TIM2->CR1 = TIM_CR1_CEN;
}

bool clock_init(void)
{
    power_init();
    bool hse_ok = hse_start();
    pll_start(hse_ok);
    SystemCoreClock = SYSCLK_HZ;
    /* No DMA anywhere yet, so the D-cache can't go stale under a peripheral. Once DMA
     * comes in, its buffers go in non-cacheable RAM (plan/00, "H7 gotchas"). */
    SCB_EnableICache();
    SCB_EnableDCache();
    /* Enable D2 domain SRAM1/2/3 (288 KB at 0x30000000) for dual-scene engine / buffers. */
    RCC->AHB2ENR |= RCC_AHB2ENR_SRAM1EN | RCC_AHB2ENR_SRAM2EN | RCC_AHB2ENR_SRAM3EN;
    (void)RCC->AHB2ENR;
    us_timer_init();
    return hse_ok;
}

uint32_t clock_sysclk_hz(void)
{
    return SYSCLK_HZ;
}

uint32_t clock_uart_hz(void)
{
    return PCLK_HZ;
}
