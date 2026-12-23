/**
 * @file
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stdbool.h>
#include <stdint.h>
#include <stm32f446xx.h>
#include "main.h"
#include "sortie.h"

#define LED_PIN	5		// LED verte LD2 sur PA5

void GPIO_Init(void){
	RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;
	GPIOA->MODER |= OUTPUT_MODE << (LED_PIN*2);		// PA5 Output LED
}

/* Sortie physique du Binary Output 1 (sortie.h) */
void sortie_physique(bool marche){
	if(marche)	GPIOA->BSRR = 1UL << LED_PIN;			// LED allumée
	else		GPIOA->BSRR = 1UL << (LED_PIN + 16);	// LED éteinte
}
