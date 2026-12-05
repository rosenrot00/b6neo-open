#include "lcd_dma.h"

/* GD32F30x reference manual, DMA0 request table and TIMER2 registers.
 * Compare events operate without enabling any timer output pins. */
enum {
    RCU_AHBEN = 0x40021014u,
    RCU_APB1RST = 0x40021010u,
    RCU_APB1EN = 0x4002101Cu,
    DMA0_CLOCK = 1u << 0u,
    TIMER2_CLOCK = 1u << 1u,
    TIMER_CTL0 = 0x40000400u,
    TIMER_DMAINTEN = 0x4000040Cu,
    TIMER_INTF = 0x40000410u,
    TIMER_SWEVG = 0x40000414u,
    TIMER_CNT = 0x40000424u,
    TIMER_PSC = 0x40000428u,
    TIMER_CAR = 0x4000042Cu,
    TIMER_CH0CV = 0x40000434u,
    TIMER_CH2CV = 0x4000043Cu,
    TIMER_CH3CV = 0x40000440u,
    TIMER_REQUESTS = (1u << 9u) | (1u << 11u) | (1u << 12u),
    DMA_INTF = 0x40020000u,
    DMA_INTC = 0x40020004u,
    DMA_CTL = 0x40020008u,
    DMA_CH_STRIDE = 0x14u,
    DMA_CNT_OFFSET = 4u,
    DMA_PADDR_OFFSET = 8u,
    DMA_MADDR_OFFSET = 12u,
    DMA_DATA = 5u,   /* TIMER2_CH0 */
    DMA_WR_LOW = 1u, /* TIMER2_CH2 */
    DMA_WR_HIGH = 2u, /* TIMER2_CH3 */
    DMA_CHEN = 1u,
    DMA_COMPLETE_INTERRUPT = 1u << 1u,
    DMA_ERROR_INTERRUPT = 1u << 3u,
    DMA_DIR_TO_PERIPHERAL = 1u << 4u,
    DMA_MEMORY_INCREMENT = 1u << 7u,
    DMA_WORD_TO_WORD = (2u << 8u) | (2u << 10u),
    DMA_PRIORITY = 1u << 12u,
    GPIOC_BOP = 0x40011010u,
    GPIOD_BOP = 0x40011410u,
    LCD_DATA_MASK = 0x3FC0u,
    LCD_WR = 1u << 2u,
    LCD_DMA_IRQ = 1u << 13u,
    /* 72 MHz timer clock, one byte per 36 ticks. Each edge has its own
     * bus slot and WR returns high before the next data change. */
    BYTE_TICKS = 36u,
    CHUNK_PIXELS = 36u,
    TIMEOUT_CYCLES = 36000u
};

#define CYCLE_COUNT 0xE0001004u
#define NVIC_ENABLE 0xE000E100u
#define NVIC_DISABLE 0xE000E180u
#define NVIC_CLEAR_PENDING 0xE000E280u
#define NVIC_PRIORITY 0xE000E40Cu
#define DMA_FLAGS(flags) (((flags) << (4u * DMA_DATA)) | \
                         ((flags) << (4u * DMA_WR_LOW)) | \
                         ((flags) << (4u * DMA_WR_HIGH)))

static uint32_t staging[2][2u * CHUNK_PIXELS];
static const uint32_t wr_low = LCD_WR << 16u;
static const uint32_t wr_high = LCD_WR;
static volatile LcdDmaStats stats;
static struct {
    const uint16_t *volatile pixels;
    unsigned width, stride, total, offset;
    unsigned buffer, bytes, next_count;
    volatile uint32_t started;
} transfer;

#ifdef LCD_DMA_TEST
extern uint32_t lcd_dma_test_read(uint32_t address);
extern void lcd_dma_test_write(uint32_t address, uintptr_t value);
#define read_reg lcd_dma_test_read
#define write_reg lcd_dma_test_write
#else
static inline uint32_t read_reg(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }
static inline void write_reg(uint32_t address, uintptr_t value)
{ *(volatile uint32_t *)(uintptr_t)address = (uint32_t)value; }
#endif

static uint32_t channel_control(unsigned channel)
{
    return DMA_CTL + channel * DMA_CH_STRIDE;
}

void lcd_dma_init(bool timing_ready)
{
    if (!timing_ready) return;
    const uint32_t clock = read_reg(RCU_APB1EN);
    if ((clock & TIMER2_CLOCK) != 0u &&
        (read_reg(TIMER_CTL0) != 0u || read_reg(TIMER_DMAINTEN) != 0u)) {
        stats.state = LCD_DMA_BUSY;
        return;
    }
    write_reg(RCU_AHBEN, read_reg(RCU_AHBEN) | DMA0_CLOCK);
    (void)read_reg(RCU_AHBEN);
    if ((read_reg(channel_control(DMA_DATA)) |
         read_reg(channel_control(DMA_WR_LOW)) |
         read_reg(channel_control(DMA_WR_HIGH))) & DMA_CHEN) {
        stats.state = LCD_DMA_BUSY;
        return;
    }
    write_reg(RCU_APB1EN, clock | TIMER2_CLOCK);
    (void)read_reg(RCU_APB1EN);
    const uint32_t reset = read_reg(RCU_APB1RST);
    write_reg(RCU_APB1RST, reset | TIMER2_CLOCK);
    write_reg(RCU_APB1RST, reset & ~TIMER2_CLOCK);
    write_reg(TIMER_PSC, 0u);
    write_reg(TIMER_CAR, BYTE_TICKS - 1u);
    write_reg(TIMER_CH0CV, 6u);
    write_reg(TIMER_CH2CV, 18u);
    write_reg(TIMER_CH3CV, 30u);
    write_reg(TIMER_SWEVG, 1u);
    /* The last WR rising edge signals completion. USB can preempt LCD. */
    write_reg(NVIC_PRIORITY, (read_reg(NVIC_PRIORITY) & ~(0xFFu << 8u)) |
                              (0x80u << 8u));
    write_reg(NVIC_CLEAR_PENDING, LCD_DMA_IRQ);
    stats.state = LCD_DMA_READY;
    write_reg(NVIC_ENABLE, LCD_DMA_IRQ);
}

LcdDmaStats lcd_dma_stats(void) { return stats; }

static void channel_start(unsigned channel, uint32_t target,
                          const uint32_t *words, unsigned count,
                          uint32_t options)
{
    const uint32_t base = channel_control(channel);
    write_reg(base + DMA_CNT_OFFSET, count);
    write_reg(base + DMA_PADDR_OFFSET, target);
    write_reg(base + DMA_MADDR_OFFSET, (uintptr_t)words);
    write_reg(base, DMA_WORD_TO_WORD | DMA_DIR_TO_PERIPHERAL | DMA_PRIORITY |
                   options | DMA_CHEN);
}

static void start_chunk(unsigned buffer, unsigned count)
{
    transfer.buffer = buffer;
    transfer.bytes = 2u * count;
    write_reg(TIMER_CNT, 0u);
    write_reg(TIMER_INTF, 0u);
#ifndef LCD_DMA_TEST
    __asm__ volatile("dmb" ::: "memory");
#endif
    channel_start(DMA_DATA, GPIOC_BOP, staging[buffer], transfer.bytes,
                  DMA_MEMORY_INCREMENT);
    channel_start(DMA_WR_LOW, GPIOD_BOP, &wr_low, transfer.bytes, 0u);
    channel_start(DMA_WR_HIGH, GPIOD_BOP, &wr_high, transfer.bytes,
                  DMA_COMPLETE_INTERRUPT | DMA_ERROR_INTERRUPT);
    transfer.started = read_reg(CYCLE_COUNT);
    write_reg(TIMER_DMAINTEN, TIMER_REQUESTS);
    write_reg(TIMER_CTL0, 1u);
}

static void stop_chunk(void)
{
    write_reg(TIMER_DMAINTEN, 0u);
    write_reg(TIMER_CTL0, 0u);
    write_reg(channel_control(DMA_DATA), 0u);
    write_reg(channel_control(DMA_WR_LOW), 0u);
    write_reg(channel_control(DMA_WR_HIGH), 0u);
    write_reg(DMA_INTC, DMA_FLAGS(0xFu));
    write_reg(NVIC_CLEAR_PENDING, LCD_DMA_IRQ);
}

static uint32_t gpio_data(uint8_t byte)
{
    const uint32_t bits = (uint32_t)byte << 6u;
    return bits | ((LCD_DATA_MASK ^ bits) << 16u);
}

static unsigned pack_chunk(uint32_t *words, const uint16_t *pixels,
                           unsigned width, unsigned stride,
                           unsigned offset, unsigned remaining)
{
    const unsigned count = remaining < CHUNK_PIXELS ? remaining : CHUNK_PIXELS;
    const uint16_t *line = pixels + (offset / width) * stride;
    unsigned column = offset % width;
    for (unsigned i = 0u; i < count; ++i) {
        if (column == width) {
            line += stride;
            column = 0u;
        }
        const uint16_t pixel = line[column++];
        words[2u * i] = gpio_data((uint8_t)(pixel >> 8u));
        words[2u * i + 1u] = gpio_data((uint8_t)pixel);
    }
    return count;
}

static unsigned prepare_chunk(unsigned buffer)
{
    if (transfer.offset == transfer.total) return 0u;
    const unsigned count = pack_chunk(staging[buffer], transfer.pixels,
        transfer.width, transfer.stride, transfer.offset,
        transfer.total - transfer.offset);
    transfer.offset += count;
    return count;
}

bool lcd_dma_begin(const uint16_t *pixels, unsigned width,
                   unsigned height, unsigned stride)
{
    if (stats.state != LCD_DMA_READY || !pixels || !width ||
        !height || stride < width) return false;
    transfer.pixels = pixels;
    transfer.width = width;
    transfer.stride = stride;
    transfer.total = width * height;
    transfer.offset = 0u;
    const unsigned count = prepare_chunk(0u);
    transfer.next_count = prepare_chunk(1u);
    write_reg(DMA_INTC, DMA_FLAGS(0xFu));
    stats.state = LCD_DMA_BUSY;
    start_chunk(0u, count);
    return true;
}

static void end_transfer(LcdDmaState result)
{
    transfer.pixels = 0;
    stats.state = result;
}

void LCD_DMA_IRQHandler(void)
{
    if (!transfer.pixels) return;
    const uint32_t flags = read_reg(DMA_INTF);
    const uint32_t complete = DMA_FLAGS(2u);
    if (!(flags & (2u << (4u * DMA_WR_HIGH))) &&
        !(flags & DMA_FLAGS(8u))) return;
    stop_chunk();
    if ((flags & DMA_FLAGS(8u)) || (flags & complete) != complete) {
        end_transfer(LCD_DMA_ERROR);
        return;
    }
    stats.bytes += transfer.bytes;
    const unsigned free_buffer = transfer.buffer;
    if (!transfer.next_count) {
        end_transfer(LCD_DMA_READY);
        return;
    }
    start_chunk(free_buffer ^ 1u, transfer.next_count);
    transfer.next_count = prepare_chunk(free_buffer);
}

LcdDmaState lcd_dma_poll(void)
{
    if (transfer.pixels &&
        (uint32_t)(read_reg(CYCLE_COUNT) - transfer.started) >= TIMEOUT_CYCLES) {
        write_reg(NVIC_DISABLE, LCD_DMA_IRQ);
        /* The interrupt may have started a new block during the check. */
        if (transfer.pixels &&
            (uint32_t)(read_reg(CYCLE_COUNT) - transfer.started) >= TIMEOUT_CYCLES) {
            LCD_DMA_IRQHandler();
            if (transfer.pixels &&
                (uint32_t)(read_reg(CYCLE_COUNT) - transfer.started) >= TIMEOUT_CYCLES) {
                stop_chunk();
                end_transfer(LCD_DMA_TIMEOUT);
            }
        }
        write_reg(NVIC_ENABLE, LCD_DMA_IRQ);
    }
    return stats.state;
}

void lcd_dma_cancel(void)
{
    if (!transfer.pixels) return;
    write_reg(NVIC_DISABLE, LCD_DMA_IRQ);
    if (transfer.pixels) {
        stop_chunk();
        end_transfer(LCD_DMA_READY);
    }
    write_reg(NVIC_ENABLE, LCD_DMA_IRQ);
}
