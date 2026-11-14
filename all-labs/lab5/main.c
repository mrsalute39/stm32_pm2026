#include <stdint.h>
#include <stm32f10x.h>

#define CS_LOW()    (GPIOA->BSRR = GPIO_BSRR_BR4)
#define CS_HIGH()   (GPIOA->BSRR = GPIO_BSRR_BS4)
#define DC_LOW()    (GPIOA->BSRR = GPIO_BSRR_BR1)
#define DC_HIGH()   (GPIOA->BSRR = GPIO_BSRR_BS1)
#define RES_LOW()   (GPIOA->BSRR = GPIO_BSRR_BR2)
#define RES_HIGH()  (GPIOA->BSRR = GPIO_BSRR_BS2)

#define DISP_WIDTH   128U
#define DISP_PAGES   8U     /* 64 пикселя / 8 */

#define GLYPH_COLS   5U
#define GLYPH_SCALE  8U
#define GLYPH_X0     ((DISP_WIDTH - GLYPH_COLS * GLYPH_SCALE) / 2U)  /* по центру */

/* Шрифт 5x7, по колонкам, bit0 - верхняя строка */
static const uint8_t font_digits[10][GLYPH_COLS] = {
	{0x3E, 0x51, 0x49, 0x45, 0x3E},  /* 0 */
	{0x00, 0x42, 0x7F, 0x40, 0x00},  /* 1 */
	{0x42, 0x61, 0x51, 0x49, 0x46},  /* 2 */
	{0x21, 0x41, 0x45, 0x4B, 0x31},  /* 3 */
	{0x18, 0x14, 0x12, 0x7F, 0x10},  /* 4 */
	{0x27, 0x45, 0x45, 0x45, 0x39},  /* 5 */
	{0x3C, 0x4A, 0x49, 0x49, 0x30},  /* 6 */
	{0x01, 0x71, 0x09, 0x05, 0x03},  /* 7 */
	{0x36, 0x49, 0x49, 0x49, 0x36},  /* 8 */
	{0x06, 0x49, 0x49, 0x29, 0x1E}   /* 9 */
};

/* Флаг выставляется в прерывании таймера раз в секунду */
static volatile uint8_t tick_flag = 0;

void delay(uint32_t ticks) {
	for (uint32_t i = 0; i < ticks; i++) {
		__NOP();
	}
}


void SPI1_Init(void) {
	/* Тактирование GPIOA, AFIO и SPI1 */
	RCC->APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_AFIOEN | RCC_APB2ENR_SPI1EN;

	GPIOA->CRL &= ~((0xFU << 4) | (0xFU << 8) | (0xFU << 16) |
	                (0xFU << 20) | (0xFU << 28));
	GPIOA->CRL |=  ((0x3U << 4) | (0x3U << 8) | (0x3U << 16) |
	                (0xBU << 20) | (0xBU << 28));

	CS_HIGH();

	SPI1->CR1 = SPI_CR1_CPOL | SPI_CR1_CPHA | SPI_CR1_MSTR |
	            SPI_CR1_BR_1 | SPI_CR1_SSM | SPI_CR1_SSI;
	SPI1->CR1 |= SPI_CR1_SPE;
}

void SPI1_Write(uint8_t data) {
	while (!(SPI1->SR & SPI_SR_TXE));
	SPI1->DR = data;
	while (SPI1->SR & SPI_SR_BSY);
}

uint8_t SPI1_Read(void) {
	while (!(SPI1->SR & SPI_SR_TXE));
	SPI1->DR = 0;                         /* запускаем обмен */
	while (!(SPI1->SR & SPI_SR_RXNE));    /* ждем данные в буфере приемника */
	return (uint8_t)SPI1->DR;
}


void display_cmd(uint8_t cmd) {
	CS_LOW();
	DC_LOW();
	delay(1000);
	SPI1_Write(cmd);
	CS_HIGH();
}

void display_init(void) {
	RES_HIGH();
	delay(100000);
	RES_LOW();
	delay(100000);
	RES_HIGH();
	delay(100000);

	display_cmd(0xAE);                       /* Display OFF */
	display_cmd(0xD5); display_cmd(0x80);    /* Clock divide / osc freq */
	display_cmd(0xA8); display_cmd(0x3F);    /* Multiplex ratio: 64 строки */
	display_cmd(0xD3); display_cmd(0x00);    /* Display offset = 0 */
	display_cmd(0x40);                       /* Start line = 0 */
	display_cmd(0x8D); display_cmd(0x14);    /* Charge pump ON */
	display_cmd(0x20); display_cmd(0x00);    /* Горизонтальный режим адресации */
	display_cmd(0xA1);                       /* Segment remap: SEG127 -> COL0 */
	display_cmd(0xC8);                       /* COM scan direction: remapped */
	display_cmd(0xDA); display_cmd(0x12);    /* COM pins config */
	display_cmd(0x81); display_cmd(0xCF);    /* Контрастность */
	display_cmd(0xD9); display_cmd(0xF1);    /* Pre-charge period */
	display_cmd(0xDB); display_cmd(0x40);    /* VCOMH deselect level */
	display_cmd(0xA4);                       /* Вывод из RAM */
	display_cmd(0xA6);                       /* Normal (не инверсия) */
	display_cmd(0xAE | 1);                   /* Display ON (0xAF) */
}

/* Вывод одной большой цифры (0..9) по центру экрана.
   Весь кадр (1024 байта) передаётся одной транзакцией: CS опускаем один раз. */
void display_digit(uint8_t digit) {
	if (digit > 9U) {
		digit = 0U;
	}

	display_cmd(0x21); display_cmd(0); display_cmd(DISP_WIDTH - 1U);  /* столбцы */
	display_cmd(0x22); display_cmd(0); display_cmd(DISP_PAGES - 1U);  /* страницы */

	CS_LOW();
	DC_HIGH();
	delay(1000);

	for (uint32_t page = 0; page < DISP_PAGES; page++) {
		for (uint32_t col = 0; col < DISP_WIDTH; col++) {
			uint8_t value = 0x00;
			if (page < 7U && col >= GLYPH_X0 && col < GLYPH_X0 + GLYPH_COLS * GLYPH_SCALE) {
				uint32_t font_col = (col - GLYPH_X0) / GLYPH_SCALE;
				if (font_digits[digit][font_col] & (1U << page)) {
					value = 0xFF;
				}
			}
			SPI1_Write(value);
		}
	}

	CS_HIGH();
}


/* Частота тактирования таймеров TIM2..7 определяется по текущим регистрам RCC,
   поэтому код работает и на HSI 8 МГц, и на PLL 72 МГц. */
static uint32_t get_tim_clock(void) {
	uint32_t sysclk;
	uint32_t cfgr = RCC->CFGR;

	switch ((cfgr >> 2) & 3U) {
	case 0:  sysclk = 8000000U; break;                   /* HSI */
	case 1:  sysclk = 8000000U; break;                   /* HSE (8 МГц на Blue Pill) */
	default: {                                           /* PLL */
		uint32_t mul = ((cfgr >> 18) & 0xFU) + 2U;
		if (mul > 16U) mul = 16U;
		uint32_t src;
		if (cfgr & RCC_CFGR_PLLSRC) {
			src = (cfgr & RCC_CFGR_PLLXTPRE) ? 4000000U : 8000000U;
		} else {
			src = 4000000U;                              /* HSI/2 */
		}
		sysclk = src * mul;
		break;
	}
	}

	/* AHB */
	uint32_t hpre = (cfgr >> 4) & 0xFU;
	static const uint8_t ahb_shift[8] = {1, 2, 3, 4, 6, 7, 8, 9};
	uint32_t hclk = (hpre >= 8U) ? (sysclk >> ahb_shift[hpre - 8U]) : sysclk;

	uint32_t ppre1 = (cfgr >> 8) & 7U;
	if (ppre1 < 4U) {
		return hclk;
	}
	return (hclk >> (ppre1 - 3U)) * 2U;
}

void TIM2_Init(void) {
	RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;

	uint32_t tim_clk = get_tim_clock();

	TIM2->PSC = (uint16_t)(tim_clk / 10000U - 1U);  /* счётный такт 10 кГц */
	TIM2->ARR = 10000U - 1U;                        /* 10000 тактов = 1 секунда */
	TIM2->EGR = TIM_EGR_UG;                         /* применить PSC/ARR */
	TIM2->SR  = 0;                                  /* сбросить флаг от UG */
	TIM2->DIER = TIM_DIER_UIE;                      /* прерывание по переполнению */

	NVIC_EnableIRQ(TIM2_IRQn);
	TIM2->CR1 |= TIM_CR1_CEN;
}

void TIM2_IRQHandler(void) {
	if (TIM2->SR & TIM_SR_UIF) {
		TIM2->SR &= ~TIM_SR_UIF;
		tick_flag = 1;
	}
}

int __attribute((noreturn)) main(void) {
	uint8_t counter = 0;

	SPI1_Init();
	display_init();
	display_digit(counter);   
	TIM2_Init();

	while (1) {
		if (tick_flag) {
			tick_flag = 0;
			counter = (counter + 1U) % 10U;   /* 0..9, потом снова 0 */
			display_digit(counter);
		}
	}
}
