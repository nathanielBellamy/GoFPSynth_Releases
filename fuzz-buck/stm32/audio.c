#include "audio.h"

#include "board.h"
#include "clock.h"

volatile audio_stats_t g_audio;

/* Two halves of AUDIO_BLOCK interleaved L/R frames, 32-bit (24-bit data, left-justified). */
#define BUF_WORDS (2u * AUDIO_BLOCK * 2u)
static int32_t s_buf[BUF_WORDS] __attribute__((section(".axi_bss"), aligned(32)));
static audio_render_fn s_render;

#define SAI_AF 6u
#define DMAMUX_REQ_SAI1_A 87u /* RM0433 table "DMAMUX1: assignment of multiplexer inputs" */

/* PLL3: 2 MHz reference x (172 + 262/8192) = 344.064 MHz VCO, /7 = 49.152 MHz (exact to 1 ppm). */
#define PLL3_REF_HZ 2000000u
#define PLL3_N 172u
#define PLL3_FRACN 262u
#define PLL3_P 7u
#define SAI_MCKDIV 2u /* MCLK = 49.152 MHz / (2 x 2) = 12.288 MHz */

static void pll3_start(bool hse)
{
    uint32_t divm = (hse ? BOARD_HSE_HZ : BOARD_HSI_HZ) / PLL3_REF_HZ;
    RCC->PLLCKSELR = (RCC->PLLCKSELR & ~RCC_PLLCKSELR_DIVM3) | (divm << RCC_PLLCKSELR_DIVM3_Pos);
    /* input range 1 (2-4 MHz), wide VCO, fractional, P out only */
    RCC->PLLCFGR &= ~(RCC_PLLCFGR_PLL3RGE | RCC_PLLCFGR_PLL3VCOSEL | RCC_PLLCFGR_PLL3FRACEN | RCC_PLLCFGR_DIVP3EN |
                      RCC_PLLCFGR_DIVQ3EN | RCC_PLLCFGR_DIVR3EN);
    RCC->PLL3FRACR = PLL3_FRACN << RCC_PLL3FRACR_FRACN3_Pos;
    RCC->PLLCFGR |= (1u << RCC_PLLCFGR_PLL3RGE_Pos) | RCC_PLLCFGR_PLL3FRACEN | RCC_PLLCFGR_DIVP3EN;
    RCC->PLL3DIVR = ((PLL3_N - 1u) << RCC_PLL3DIVR_N3_Pos) | ((PLL3_P - 1u) << RCC_PLL3DIVR_P3_Pos) |
                    (1u << RCC_PLL3DIVR_Q3_Pos) | (1u << RCC_PLL3DIVR_R3_Pos);
    RCC->CR |= RCC_CR_PLL3ON;
    while (!(RCC->CR & RCC_CR_PLL3RDY)) {
    }
    /* SAI1 kernel clock = pll3_p (SAI1SEL = 010) */
    RCC->D2CCIP1R = (RCC->D2CCIP1R & ~RCC_D2CCIP1R_SAI1SEL) | (2u << RCC_D2CCIP1R_SAI1SEL_Pos);
}

static void pins_init(void)
{
    RCC->AHB4ENR |= RCC_AHB4ENR_GPIOEEN;
    (void)RCC->AHB4ENR;
    const uint32_t pins[] = {2u, 4u, 5u, 6u}; /* MCLK, FS, SCK, SD */
    for (unsigned i = 0; i < 4; i++) {
        uint32_t p = pins[i];
        GPIOE->MODER = (GPIOE->MODER & ~(3u << (p * 2u))) | (2u << (p * 2u));   /* alternate */
        GPIOE->OSPEEDR |= 3u << (p * 2u);                                         /* very high */
        GPIOE->AFR[0] = (GPIOE->AFR[0] & ~(0xFu << (p * 4u))) | (SAI_AF << (p * 4u));
    }
}

static void sai_init(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_SAI1EN;
    (void)RCC->APB2ENR;
    SAI_Block_TypeDef *sai = SAI1_Block_A;
    sai->CR1 = 0;
    while (sai->CR1 & SAI_xCR1_SAIEN) {
    }
    /* master transmitter, free protocol, 32-bit data, I2S clock edge (change on falling), DMA,
     * MCLK = kernel / (MCKDIV x 2) */
    sai->CR1 = (7u << SAI_xCR1_DS_Pos) | SAI_xCR1_CKSTR | SAI_xCR1_DMAEN | (SAI_MCKDIV << SAI_xCR1_MCKDIV_Pos);
    sai->CR2 = (2u << SAI_xCR2_FTH_Pos); /* FIFO half */
    /* I2S frame: 64 bits, FS 32 bits = channel (low = left), one bit before the first data bit */
    sai->FRCR = (63u << SAI_xFRCR_FRL_Pos) | (31u << SAI_xFRCR_FSALL_Pos) | SAI_xFRCR_FSDEF | SAI_xFRCR_FSOFF;
    sai->SLOTR = (1u << SAI_xSLOTR_NBSLOT_Pos) | (3u << SAI_xSLOTR_SLOTEN_Pos); /* 2 slots of 32 */
}

static void dma_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_DMA1EN;
    (void)RCC->AHB1ENR;
    DMA_Stream_TypeDef *s = DMA1_Stream0;
    s->CR = 0;
    while (s->CR & DMA_SxCR_EN) {
    }
    DMA1->LIFCR = 0x3Du; /* stream 0's flags */
    DMAMUX1_Channel0->CCR = DMAMUX_REQ_SAI1_A;
    s->PAR = (uint32_t)&SAI1_Block_A->DR;
    s->M0AR = (uint32_t)s_buf;
    s->NDTR = BUF_WORDS;
    s->FCR = 0; /* direct mode */
    s->CR = (1u << DMA_SxCR_DIR_Pos) | DMA_SxCR_MINC | (2u << DMA_SxCR_PSIZE_Pos) | (2u << DMA_SxCR_MSIZE_Pos) |
            DMA_SxCR_CIRC | (3u << DMA_SxCR_PL_Pos) | DMA_SxCR_HTIE | DMA_SxCR_TCIE | DMA_SxCR_TEIE |
            DMA_SxCR_DMEIE;
    NVIC_SetPriority(DMA1_Stream0_IRQn, 0); /* audio first */
    NVIC_EnableIRQ(DMA1_Stream0_IRQn);
}

static void cycles_init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->LAR = 0xC5ACCE55u; /* unlock (Cortex-M7) */
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

uint32_t audio_block_cycles(void) { return clock_sysclk_hz() / AUDIO_RATE * AUDIO_BLOCK; }

static void fill(unsigned half)
{
    uint32_t t0 = DWT->CYCCNT;
    static float l[AUDIO_BLOCK], r[AUDIO_BLOCK];
    if (s_render) s_render(l, r, AUDIO_BLOCK);
    int32_t *out = &s_buf[half * AUDIO_BLOCK * 2u];
    for (uint32_t i = 0; i < AUDIO_BLOCK; i++) {
        float a = l[i] > 1.f ? 1.f : l[i] < -1.f ? -1.f : l[i];
        float b = r[i] > 1.f ? 1.f : r[i] < -1.f ? -1.f : r[i];
        out[2u * i] = (int32_t)(a * 2147483392.f);
        out[2u * i + 1u] = (int32_t)(b * 2147483392.f);
    }
    SCB_CleanDCache_by_Addr((uint32_t *)out, (int32_t)(AUDIO_BLOCK * 2u * sizeof(int32_t)));
    uint32_t dt = DWT->CYCCNT - t0;
    g_audio.cycles_last = dt;
    if (dt > g_audio.cycles_max) g_audio.cycles_max = dt;
    g_audio.blocks++;
}

void DMA1_Stream0_IRQHandler(void)
{
    uint32_t isr = DMA1->LISR;
    if (isr & (DMA_LISR_TEIF0 | DMA_LISR_DMEIF0 | DMA_LISR_FEIF0)) {
        DMA1->LIFCR = DMA_LIFCR_CTEIF0 | DMA_LIFCR_CDMEIF0 | DMA_LIFCR_CFEIF0;
        g_audio.dma_errors++;
    }
    if (isr & DMA_LISR_HTIF0) { /* the first half has played: refill it */
        DMA1->LIFCR = DMA_LIFCR_CHTIF0;
        fill(0);
    }
    if (isr & DMA_LISR_TCIF0) {
        DMA1->LIFCR = DMA_LIFCR_CTCIF0;
        fill(1);
    }
}

void audio_init(audio_render_fn render, bool hse)
{
    s_render = render;
    for (uint32_t i = 0; i < BUF_WORDS; i++) s_buf[i] = 0;
    SCB_CleanDCache_by_Addr((uint32_t *)s_buf, (int32_t)sizeof s_buf);
    cycles_init();
    pll3_start(hse);
    pins_init();
    sai_init();
    dma_init();
    DMA1_Stream0->CR |= DMA_SxCR_EN;
    SAI1_Block_A->CR1 |= SAI_xCR1_SAIEN; /* the FIFO fills from the DMA, then the clocks start */
}
