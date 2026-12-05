#include "lcd_keys.h"
#include "lcd_dma.h"
#include "../ui/renderer.h"

#include <stddef.h>

/* Parallel LCD bus, panel initialization and key inputs. */
#define RCU_APB2EN 0x40021018u
#define AFIO_PCF0  0x40010004u
#define GPIOA      0x40010800u
#define GPIOB      0x40010C00u
#define GPIOC      0x40011000u
#define GPIOD      0x40011400u
#define GPIO_ISTAT 0x08u
#define GPIO_OCTL  0x0Cu
#define GPIO_BOP   0x10u
#define GPIO_BC    0x14u
#define LCD_DATA_MASK 0x00003FC0u
#define LCD_CS  (1u << 11)
#define LCD_DC  (1u << 3)
#define LCD_RST (1u << 12)
#define LCD_RD  (1u << 15)
#define LCD_WR  (1u << 2)
#define LCD_PANEL_CONTROL (1u << 15)

static volatile uint32_t *mmio(uint32_t address)
{
    return (volatile uint32_t *)(uintptr_t)address;
}

#ifdef LCD_TEST
extern uint32_t lcd_test_read_gpio(uint32_t address);
extern void lcd_test_write_gpio(uint32_t address, uint32_t value);
#define read_gpio lcd_test_read_gpio
#define write_gpio lcd_test_write_gpio
#else
static inline uint32_t read_gpio(uint32_t address) { return *mmio(address); }
static inline void write_gpio(uint32_t address, uint32_t value)
{ *mmio(address) = value; }
#endif

static void gpio_mode(uint32_t base, unsigned pin, uint32_t nibble)
{
    volatile uint32_t *control = mmio(base + (pin < 8u ? 0u : 4u));
    unsigned shift = (pin & 7u) * 4u;
    *control = (*control & ~(15u << shift)) | (nibble << shift);
}

static void configure_pins(void)
{
    /* PB3 is shared with JTAG. Disable JTAG to use it as GPIO while
     * retaining SWD. */
    *mmio(RCU_APB2EN) |= 0x3Du;
    *mmio(AFIO_PCF0) = (*mmio(AFIO_PCF0) & 0xF8FFFFFFu) | 0x02000000u;

    /* Put active-low LCD controls high before configuring outputs. */
    *mmio(GPIOB + GPIO_BOP) = LCD_CS | LCD_RST | LCD_RD;
    *mmio(GPIOD + GPIO_BOP) = LCD_WR;
    /* PA15 stays low during panel initialization and USB attach. */
    *mmio(GPIOA + GPIO_BC) = LCD_PANEL_CONTROL;
    for (unsigned pin = 6u; pin <= 13u; ++pin) gpio_mode(GPIOC, pin, 3u);
    gpio_mode(GPIOB, 3u, 3u);
    gpio_mode(GPIOB, 11u, 3u);
    gpio_mode(GPIOB, 12u, 3u);
    gpio_mode(GPIOB, 15u, 3u);
    gpio_mode(GPIOD, 2u, 3u);
    gpio_mode(GPIOA, 15u, 2u);

    /* Active-low keys: PC14, PA10, PC15. Do not assign +/-/Enter yet. */
    *mmio(GPIOC + GPIO_BOP) = (1u << 14) | (1u << 15);
    *mmio(GPIOA + GPIO_BOP) = 1u << 10;
    gpio_mode(GPIOC, 14u, 8u);
    gpio_mode(GPIOA, 10u, 8u);
    gpio_mode(GPIOC, 15u, 8u);
}

static void write_byte(uint8_t value, bool data)
{
    write_gpio(GPIOB + (data ? GPIO_BOP : GPIO_BC), LCD_DC);
    write_gpio(GPIOB + GPIO_BC, LCD_CS);
    uint32_t pins = read_gpio(GPIOC + GPIO_OCTL);
    write_gpio(GPIOC + GPIO_OCTL,
               (pins & ~LCD_DATA_MASK) | ((uint32_t)value << 6u));
    write_gpio(GPIOD + GPIO_BC, LCD_WR);
    write_gpio(GPIOD + GPIO_BOP, LCD_WR);
    write_gpio(GPIOB + GPIO_BOP, LCD_CS);
}

static void command(uint8_t value) { write_byte(value, false); }
static void data8(uint8_t value) { write_byte(value, true); }
static void data16(uint16_t value)
{
    data8((uint8_t)(value >> 8u));
    data8((uint8_t)value);
}

static uint8_t read_data(DelayMsCallback delay_ms, void *context)
{
    /* Read with CS low, WR high and D/C high. Lower RD for the sample, then
     * release RD before CS. */
    *mmio(GPIOB + GPIO_BC) = LCD_CS;
    *mmio(GPIOD + GPIO_BOP) = LCD_WR;
    *mmio(GPIOB + GPIO_BOP) = LCD_DC;
    *mmio(GPIOB + GPIO_BC) = LCD_RD;
    delay_ms(context, 1u);
    uint8_t value = (uint8_t)(*mmio(GPIOC + GPIO_ISTAT) >> 6u);
    delay_ms(context, 1u);
    *mmio(GPIOB + GPIO_BOP) = LCD_RD;
    *mmio(GPIOB + GPIO_BOP) = LCD_CS;
    return value;
}

static uint8_t read_panel_id(DelayMsCallback delay_ms, void *context)
{
    command(0xDAu);
    for (unsigned pin = 6u; pin <= 13u; ++pin) gpio_mode(GPIOC, pin, 4u);
    delay_ms(context, 1u);
    uint8_t id = 0u;
    for (unsigned read = 0u; read < 3u; ++read)
        id = read_data(delay_ms, context);
    delay_ms(context, 1u);
    for (unsigned pin = 6u; pin <= 13u; ++pin) gpio_mode(GPIOC, pin, 3u);
    return id;
}

/* Initialization sequences for panel IDs 0x83 and 0x98, encoded as command,
 * length and data. */
static const uint8_t init_83[] = {
    0xB1,3,0x05,0x3C,0x3C, 0xB2,3,0x05,0x3C,0x3C,
    0xB3,6,0x05,0x3C,0x3C,0x05,0x3C,0x3C, 0xB4,1,0x03,
    0xC0,3,0x28,0x08,0x04, 0xC1,1,0xC0, 0xC2,2,0x0D,0x00,
    0xC3,2,0x8D,0x2A, 0xC4,2,0x8D,0xEE, 0xC5,1,0x1A,
    0x36,1,0xA8,
    0xE0,16,0x04,0x22,0x07,0x0A,0x2E,0x30,0x25,0x2A,
            0x28,0x26,0x2E,0x3A,0x00,0x01,0x03,0x13,
    0xE1,16,0x04,0x16,0x06,0x0D,0x2D,0x26,0x23,0x27,
            0x27,0x25,0x2D,0x3B,0x00,0x01,0x04,0x13,
    0x3A,1,0x05, 0x29,0,
    0xF0,1,0x11, 0xF4,4,0xC0,0x68,0x55,0x05
};

static const uint8_t init_98[] = {
    0xDF,2,0x98,0x50, 0xDE,1,0x00, 0xB2,2,0x11,0x00,
    0xB7,2,0x1D,0x15, 0xB9,3,0x17,0x03,0x00,
    0xBB,6,0x38,0x42,0x80,0xBB,0x7F,0xEF,
    0xC1,5,0x24,0x03,0x82,0x03,0x82,
    0xC3,8,0x01,0xA8,0xFE,0x3F,0x87,0xF2,0xA2,0xA2,
    0xC4,7,0x00,0x00,0x50,0x49,0x44,0x35,0x16,
    0xC8,32,0x7F,0x7D,0x76,0x6D,0x2A,0x29,0x25,0x27,
             0x28,0x29,0x2A,0x26,0x26,0x26,0xA4,0x0E,
             0x3F,0x3D,0x36,0x2D,0x2A,0x29,0x25,0x27,
             0x28,0x29,0x2A,0x26,0x26,0x26,0xA4,0x0E,
    0xD0,4,0x06,0x84,0x98,0x0F, 0xD3,2,0x1F,0xFF,
    0xD7,1,0x6B, 0xDE,1,0x01, 0xB2,2,0x10,0xA2,
    0xB7,4,0x19,0x15,0x1D,0x20, 0xC2,3,0x16,0x00,0xEE,
    0xC5,2,0x11,0x00,
    0x2A,4,0x00,0x00,0x00,0x7F,
    0x2B,4,0x00,0x00,0x00,0x9F,
    0x35,1,0x00, 0x36,1,0xA0, 0x3A,1,0x05,
    0x29,0, 0x2C,0
};

_Static_assert(sizeof(init_83) == 97u, "LCD ID 0x83 table length");
_Static_assert(sizeof(init_98) == 148u, "LCD ID 0x98 table length");

static bool run_table(const uint8_t *table, size_t length)
{
    size_t offset = 0u;
    while (offset + 2u <= length) {
        uint8_t opcode = table[offset++];
        uint8_t count = table[offset++];
        if ((size_t)count > length - offset) return false;
        command(opcode);
        for (unsigned i = 0u; i < count; ++i) data8(table[offset++]);
    }
    return offset == length;
}

static void window(const Lcd *lcd, uint8_t x0, uint8_t y0,
                   uint8_t x1, uint8_t y1)
{
    uint16_t dx = lcd->id == 0x83u ? 1u : 0u;
    uint16_t dy = lcd->id == 0x83u ? 2u : 0u;
    command(0x2Au);
    data16((uint16_t)(x0 + dx));
    data16((uint16_t)(x1 + dx));
    command(0x2Bu);
    data16((uint16_t)(y0 + dy));
    data16((uint16_t)(y1 + dy));
    command(0x2Cu);
}

static bool valid_rect(const Lcd *lcd, uint8_t x0, uint8_t y0,
                       uint8_t x1, uint8_t y1)
{
    return lcd && lcd->ready && (lcd->id == 0x83u || lcd->id == 0x98u) &&
           x0 <= x1 && y0 <= y1 && x1 < 160u && y1 < 128u;
}

static inline void stream_byte(uint8_t value)
{
    const uint32_t bits = (uint32_t)value << 6u;
    /* Set and clear only PC6..PC13. Other GPIOC outputs can change while
     * the display is streaming without having their values overwritten. */
    write_gpio(GPIOC + GPIO_BOP, bits | ((LCD_DATA_MASK ^ bits) << 16u));
    write_gpio(GPIOD + GPIO_BC, LCD_WR);
    write_gpio(GPIOD + GPIO_BOP, LCD_WR);
}

static struct {
    uint16_t pixels[LCD_STRIP_PIXELS];
    uint8_t x0, y0, x1, y1;
    bool active;
} pending;

static void select_pixels(const Lcd *lcd, uint8_t x0, uint8_t y0,
                          uint8_t x1, uint8_t y1)
{
    window(lcd, x0, y0, x1, y1);
    write_gpio(GPIOB + GPIO_BOP, LCD_DC);
    write_gpio(GPIOB + GPIO_BC, LCD_CS);
}

bool lcd_write_rect(const Lcd *lcd, uint8_t x0, uint8_t y0,
                       uint8_t x1, uint8_t y1, const uint16_t *pixels,
                       unsigned stride)
{
    if (!pixels || !valid_rect(lcd, x0, y0, x1, y1)) return false;
    const unsigned width = (unsigned)x1 - x0 + 1u;
    if (stride < width) return false;
    if (pending.active) return false;
    select_pixels(lcd, x0, y0, x1, y1);
    const unsigned height = (unsigned)y1 - y0 + 1u;
    for (unsigned row = 0u; row < height; ++row) {
        const uint16_t *line = pixels + row * stride;
        for (unsigned col = 0u; col < width; ++col) {
            const uint16_t pixel = line[col];
            stream_byte((uint8_t)(pixel >> 8u));
            stream_byte((uint8_t)pixel);
        }
    }
    write_gpio(GPIOB + GPIO_BOP, LCD_CS);
    return true;
}

bool lcd_submit_rect(const Lcd *lcd, uint8_t x0, uint8_t y0,
                     uint8_t x1, uint8_t y1, const uint16_t *pixels,
                     unsigned stride)
{
    if (pending.active || !pixels || !valid_rect(lcd, x0, y0, x1, y1))
        return false;
    const unsigned width = (unsigned)x1 - x0 + 1u;
    const unsigned height = (unsigned)y1 - y0 + 1u;
    if (stride < width || width * height > LCD_STRIP_PIXELS) return false;
    if (lcd_dma_stats().state != LCD_DMA_READY)
        return lcd_write_rect(lcd, x0, y0, x1, y1, pixels, stride);

    for (unsigned row = 0u; row < height; ++row)
        for (unsigned col = 0u; col < width; ++col)
            pending.pixels[row * width + col] = pixels[row * stride + col];
    pending.x0 = x0;
    pending.y0 = y0;
    pending.x1 = x1;
    pending.y1 = y1;
    select_pixels(lcd, x0, y0, x1, y1);
    pending.active = lcd_dma_begin(pending.pixels, width, height, width);
    if (pending.active) return true;
    write_gpio(GPIOB + GPIO_BOP, LCD_CS);
    return lcd_write_rect(lcd, x0, y0, x1, y1, pixels, stride);
}

bool lcd_service_rect(const Lcd *lcd)
{
    if (!pending.active) return true;
    const LcdDmaState state = lcd_dma_poll();
    if (state == LCD_DMA_BUSY) return true;
    pending.active = false;
    write_gpio(GPIOB + GPIO_BOP, LCD_CS);
    if (state == LCD_DMA_READY) return true;
    /* Restart from the original window after an incomplete transfer. */
    write_gpio(GPIOD + GPIO_BOP, LCD_WR);
    return lcd_write_rect(lcd, pending.x0, pending.y0, pending.x1, pending.y1,
                     pending.pixels, (unsigned)pending.x1 - pending.x0 + 1u);
}

bool lcd_rect_pending(void) { return pending.active; }

void lcd_cancel_rect(void)
{
    if (!pending.active) return;
    lcd_dma_cancel();
    pending.active = false;
    write_gpio(GPIOB + GPIO_BOP, LCD_CS);
    write_gpio(GPIOD + GPIO_BOP, LCD_WR);
}

bool lcd_fill_rect(const Lcd *lcd, uint8_t x0, uint8_t y0,
                      uint8_t x1, uint8_t y1, uint16_t color)
{
    if (!valid_rect(lcd, x0, y0, x1, y1)) return false;
    if (pending.active) return false;
    window(lcd, x0, y0, x1, y1);
    uint32_t count = (uint32_t)(x1 - x0 + 1u) * (y1 - y0 + 1u);
    for (uint32_t i = 0u; i < count; ++i) data16(color);
    return true;
}

bool lcd_init(Lcd *lcd, DelayMsCallback delay_ms, void *delay_context)
{
    if (!lcd || !delay_ms) return false;
    lcd->ready = false;
    lcd->id = 0u;
    configure_pins();
    *mmio(GPIOB + GPIO_BC) = LCD_RST;
    delay_ms(delay_context, 100u);
    *mmio(GPIOB + GPIO_BOP) = LCD_RST;
    delay_ms(delay_context, 100u);
    command(0x11u);
    delay_ms(delay_context, 120u);
    lcd->id = read_panel_id(delay_ms, delay_context);
    if (lcd->id == 0x83u) {
        if (!run_table(init_83, sizeof(init_83))) return false;
    } else if (lcd->id == 0x98u) {
        if (!run_table(init_98, sizeof(init_98))) return false;
    } else {
        return false;
    }
    lcd->ready = true;
    if (!lcd_fill_rect(lcd, 0u, 0u, 159u, 127u, 0x0000u))
        return false;
    return true;
}

bool lcd_probe_color(Lcd *lcd, uint8_t panel_id, uint16_t color,
                        DelayMsCallback delay_ms, void *delay_context)
{
    if (!lcd || !delay_ms ||
        (panel_id != 0x83u && panel_id != 0x98u)) return false;
    lcd->ready = false;
    configure_pins();
    *mmio(GPIOB + GPIO_BC) = LCD_RST;
    delay_ms(delay_context, 100u);
    *mmio(GPIOB + GPIO_BOP) = LCD_RST;
    delay_ms(delay_context, 100u);
    command(0x11u);
    delay_ms(delay_context, 120u);
    lcd->id = panel_id;
    const uint8_t *table = panel_id == 0x83u ? init_83 : init_98;
    size_t length = panel_id == 0x83u ? sizeof(init_83) : sizeof(init_98);
    if (!run_table(table, length)) return false;
    lcd->ready = true;
    if (!lcd_fill_rect(lcd, 0u, 0u, 159u, 127u, color)) return false;
    return true;
}

uint8_t keys_raw_pressed(void)
{
    uint8_t result = 0u;
    if ((*mmio(GPIOC + GPIO_ISTAT) & (1u << 14)) == 0u)
        result |= RAW_KEY_PC14;
    if ((*mmio(GPIOA + GPIO_ISTAT) & (1u << 10)) == 0u)
        result |= RAW_KEY_PA10;
    if ((*mmio(GPIOC + GPIO_ISTAT) & (1u << 15)) == 0u)
        result |= RAW_KEY_PC15;
    return result;
}
