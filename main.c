#include <stdint.h>
#include <stm32f10x.h>

#define UART_BAUD 9600UL

/* ================= Библиотека UART ================= */

static uint32_t get_pclk2(void) {
	uint32_t sysclk;
	uint32_t cfgr = RCC->CFGR;

	switch ((cfgr >> 2) & 3U) {
	case 0:
	case 1:  sysclk = 8000000U; break;
	default: {
		uint32_t mul = ((cfgr >> 18) & 0xFU) + 2U;
		if (mul > 16U) mul = 16U;
		uint32_t src;
		if (cfgr & RCC_CFGR_PLLSRC) {
			src = (cfgr & RCC_CFGR_PLLXTPRE) ? 4000000U : 8000000U;
		} else {
			src = 4000000U;
		}
		sysclk = src * mul;
		break;
	}
	}

	uint32_t hpre = (cfgr >> 4) & 0xFU;
	static const uint8_t ahb_shift[8] = {1, 2, 3, 4, 6, 7, 8, 9};
	uint32_t hclk = (hpre >= 8U) ? (sysclk >> ahb_shift[hpre - 8U]) : sysclk;

	uint32_t ppre2 = (cfgr >> 11) & 7U;
	return (ppre2 < 4U) ? hclk : (hclk >> (ppre2 - 3U));
}

void UART_Init(void) {
	RCC->APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_AFIOEN | RCC_APB2ENR_USART1EN;

	/* PA9: AF push-pull 50 МГц; PA10: вход с подтяжкой к питанию */
	GPIOA->CRH &= ~((0xFU << 4) | (0xFU << 8));
	GPIOA->CRH |=  ((0xBU << 4) | (0x8U << 8));
	GPIOA->BSRR = GPIO_BSRR_BS10;

	USART1->BRR = (uint16_t)((get_pclk2() + UART_BAUD / 2U) / UART_BAUD);
	USART1->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE;
}

void UART_Write(uint8_t data) {
	while (!(USART1->SR & USART_SR_TXE));
	USART1->DR = data;
}

uint8_t UART_Read(void) {
	while (!(USART1->SR & USART_SR_RXNE));
	return (uint8_t)USART1->DR;
}

static void uart_puts(const char *s) {
	while (*s) {
		UART_Write((uint8_t)*s++);
	}
}

static void uart_put_int(int32_t value) {
	char buf[12];
	uint32_t pos = 0;
	uint32_t mag;

	if (value < 0) {
		UART_Write('-');
		mag = (uint32_t)(-(value + 1)) + 1U;
	} else {
		mag = (uint32_t)value;
	}
	do {
		buf[pos++] = (char)('0' + (mag % 10U));
		mag /= 10U;
	} while (mag != 0U);
	while (pos > 0U) {
		UART_Write((uint8_t)buf[--pos]);
	}
}

/* ================= Калькулятор (посимвольный) ================= */

typedef enum { ERR_NONE = 0, ERR_SYNTAX, ERR_RANGE, ERR_DIV0 } err_t;

static int64_t cur;        /* накапливаемая величина текущего операнда */
static uint8_t digits;     /* сколько цифр уже введено в текущем операнде */
static uint8_t sign_seen;  /* был ли знак перед операндом */
static uint8_t neg;        /* знак отрицательный */
static uint8_t in_b;       /* 0 - вводим первый операнд, 1 - второй */
static int32_t opnd_a;
static char    op;
static err_t   err;

static void calc_reset(void) {
	cur = 0; digits = 0; sign_seen = 0; neg = 0;
	in_b = 0; opnd_a = 0; op = 0; err = ERR_NONE;
}

/* Закрывает текущий операнд, возвращает его значение */
static int32_t take_operand(void) {
	int64_t v = neg ? -cur : cur;
	if (v > INT32_MAX || v < INT32_MIN) {
		if (err == ERR_NONE) err = ERR_RANGE;
		v = 0;
	}
	cur = 0; digits = 0; sign_seen = 0; neg = 0;
	return (int32_t)v;
}

static void calc_finish(void) {
	/* пустая строка (например, LF после CR) - ничего не делаем */
	if (!in_b && digits == 0 && !sign_seen && err == ERR_NONE) {
		return;
	}

	uart_puts("\r\n");

	if (err == ERR_NONE && (!in_b || digits == 0)) {
		err = ERR_SYNTAX;
	}

	int32_t b = 0;
	if (err == ERR_NONE) {
		b = take_operand();
	}

	if (err == ERR_NONE) {
		int64_t r = 0;
		switch (op) {
		case '+': r = (int64_t)opnd_a + b; break;
		case '-': r = (int64_t)opnd_a - b; break;
		case '*': r = (int64_t)opnd_a * b; break;
		default:
			if (b == 0)       err = ERR_DIV0;
			else if (b == -1) r = -(int64_t)opnd_a;
			else              r = opnd_a / b;
			break;
		}
		if (err == ERR_NONE && (r > INT32_MAX || r < INT32_MIN)) {
			err = ERR_RANGE;
		}
		if (err == ERR_NONE) {
			uart_puts("= ");
			uart_put_int((int32_t)r);
			uart_puts("\r\n");
		}
	}

	switch (err) {
	case ERR_SYNTAX: uart_puts("Error: syntax\r\n");           break;
	case ERR_RANGE:  uart_puts("Error: overflow\r\n");         break;
	case ERR_DIV0:   uart_puts("Error: division by zero\r\n"); break;
	default: break;
	}

	calc_reset();
	uart_puts("> ");
}

/* Обработка одного принятого символа */
static void calc_feed(char c) {
	if (c == '\r' || c == '\n' || c == '=') {
		if (c == '=') UART_Write('=');
		calc_finish();
		return;
	}
	if (c == ' ' || c == '\t') {
		return;
	}

	UART_Write((uint8_t)c);                       /* эхо */

	if (c >= '0' && c <= '9') {
		if (cur <= 2147483648LL) {
			cur = cur * 10 + (c - '0');
		}
		digits++;
		return;
	}

	if ((c == '+' || c == '-') && digits == 0 && !sign_seen) {
		sign_seen = 1;                            /* знак числа */
		neg = (c == '-');
		return;
	}

	if ((c == '+' || c == '-' || c == '*' || c == '/') && !in_b && digits > 0) {
		opnd_a = take_operand();                  /* бинарная операция */
		op = c;
		in_b = 1;
		return;
	}

	if (err == ERR_NONE) {
		err = ERR_SYNTAX;                         /* ждём Enter, затем ошибка */
	}
}

int __attribute__((noreturn)) main(void) {
	UART_Init();
	calc_reset();
	uart_puts("Calculator. Check how to use in comments or README.md\r\n> ");

	for (;;) {
		calc_feed((char)UART_Read());
	}
}
