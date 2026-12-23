/**
 * @file
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stm32f446xx.h>
#include "main.h"
#include "serial.h"

#define RX_SIZE		1024		// octets reçus du LoRa-E5, pas encore lus
#define LINE_SIZE	1024		// ligne du LoRa-E5 en cours

static volatile uint8_t rx_buffer[RX_SIZE];
static volatile uint32_t rx_head = 0;		// écrit par l'interruption
static volatile uint32_t rx_tail = 0;		// lu par serial_read_line
static char line_buffer[LINE_SIZE];
static uint32_t line_length = 0;
static bool opened = false;

//////////////////////////////////////////////
////////////// USART2 : CONSOLE //////////////
//////////////////////////////////////////////

void USART2_Init(void){
	RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;
	RCC->APB1ENR |= RCC_APB1ENR_USART2EN;
	GPIOA->MODER |= ALT_MODE<<4;					// PA2
	GPIOA->AFR[0] |= 7<<8;							// USART2
	USART2->BRR  = 139;								// 115200 - APB1:16Mhz
	USART2->CR1 = USART_CR1_UE | USART_CR1_TE;		// TX
}

/* Sortie de printf (syscalls.c), CR LF en fin de ligne */
int __io_putchar(int ch){
	if(ch == '\n'){
		USART2->DR = '\r';
		while( (USART2->SR & USART_SR_TXE)==0 );
	}
	USART2->DR = ch;
	while( (USART2->SR & USART_SR_TXE)==0 );
	return ch;
}

//////////////////////////////////////////////
////////// USART1 : LORA-E5 (serial.h) ///////
//////////////////////////////////////////////

/* Un octet du LoRa-E5 ; lire SR puis DR efface RXNE et ORE */
void USART1_IRQHandler(void){
	uint8_t data;
	uint32_t next;

	if( (USART1->SR & (USART_SR_RXNE | USART_SR_ORE))==0 )	return;
	data = USART1->DR;
	next = (rx_head + 1) % RX_SIZE;
	if(next == rx_tail)	return;						// tampon plein : octet perdu
	rx_buffer[rx_head] = data;
	rx_head = next;
}

static void USART1_TransmitChar(uint8_t data){
	USART1->DR = data;
	while( (USART1->SR & USART_SR_TXE)==0 );
}

bool serial_open(const char *path, char *error, size_t error_size){
	(void)path;
	(void)error;
	(void)error_size;
	RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;
	RCC->APB2ENR |= RCC_APB2ENR_USART1EN;
	GPIOA->MODER |= ALT_MODE<<18;					// PA9  (D8) vers RX du LoRa-E5
	GPIOA->MODER |= ALT_MODE<<20;					// PA10 (D2) depuis TX du LoRa-E5
	GPIOA->PUPDR |= 1<<20;							// PA10 pull-up : repos si module débranché
	GPIOA->AFR[1] |= 7<<4;							// USART1
	GPIOA->AFR[1] |= 7<<8;							// USART1
	USART1->BRR  = 1667;							// 9600 - APB2:16Mhz
	rx_tail = rx_head;
	line_length = 0;
	USART1->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;
	NVIC_EnableIRQ(USART1_IRQn);
	opened = true;
	return true;
}

void serial_close(void){
	NVIC_DisableIRQ(USART1_IRQn);
	USART1->CR1 = 0;
	opened = false;
}

/* La commande, suivie de CR LF */
bool serial_write_line(const char *text){
	if(!opened)	return false;
	while(*text != '\0')	USART1_TransmitChar(*text++);
	USART1_TransmitChar('\r');
	USART1_TransmitChar('\n');
	return true;
}

/* Une ligne du module sans CR ni octets non imprimables ; lignes vides
   sautées, 1 Ko sans fin de ligne jeté */
enum serial_read serial_read_line(char *line, size_t size){
	char c;
	size_t i, n;

	if(!opened)	return SERIAL_ERROR;
	while(rx_tail != rx_head){
		c = rx_buffer[rx_tail];
		rx_tail = (rx_tail + 1) % RX_SIZE;
		if(c != '\n'){
			if(line_length == LINE_SIZE)	line_length = 0;
			line_buffer[line_length++] = c;
			continue;
		}
		n = 0;
		for(i = 0; i < line_length && n + 1 < size; i++){
			if(line_buffer[i] >= ' ' && line_buffer[i] <= '~')	line[n++] = line_buffer[i];
		}
		line[n] = '\0';
		line_length = 0;
		if(n > 0)	return SERIAL_LINE;
	}
	return SERIAL_NONE;
}
