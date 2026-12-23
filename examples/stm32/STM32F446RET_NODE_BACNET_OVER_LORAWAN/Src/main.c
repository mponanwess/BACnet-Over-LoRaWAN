/**
 * @file
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stdint.h>
#include <stdio.h>
#include <stm32f446xx.h>
#include "main.h"
#include "bacnet-config.h"


int main(void)
{
	char *arguments[] = { "noeud", NOEUD_INSTANCE, NOEUD_NOM, NULL };

	SCB->CPACR |= (3UL << 20) | (3UL << 22);	// FPU
	GPIO_Init();
	USART2_Init();
	setvbuf(stdout, NULL, _IONBF, 0);			// printf sans tampon
	noeud_main(3, arguments);					// ne revient qu'en cas d'erreur

	while(1){
		__WFI();
	}
}
