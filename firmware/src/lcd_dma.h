#ifndef APP_LCD_DMA_H
#define APP_LCD_DMA_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    LCD_DMA_OFF = 0,
    LCD_DMA_READY,
    LCD_DMA_BUSY,
    LCD_DMA_TIMEOUT,
    LCD_DMA_ERROR
} LcdDmaState;

typedef struct {
    uint32_t bytes;
    LcdDmaState state;
} LcdDmaStats;

void lcd_dma_init(bool timing_ready);
LcdDmaStats lcd_dma_stats(void);
/* Select LCD pixel data before starting. The caller owns CS and keeps the
 * source immutable until poll reports completion or after cancel returns. */
bool lcd_dma_begin(const uint16_t *pixels, unsigned width,
                   unsigned height, unsigned stride);
LcdDmaState lcd_dma_poll(void);
void lcd_dma_cancel(void);
void LCD_DMA_IRQHandler(void);

#endif
