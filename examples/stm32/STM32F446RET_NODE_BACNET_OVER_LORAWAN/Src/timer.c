/**
 * @file
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stdint.h>
#include <stm32f446xx.h>
#include "bacnet/basic/sys/mstimer.h"
#include "acces-at.h"

static volatile uint32_t ticks = 0;

void SysTick_Handler(void){
	ticks++;
	mstimer_callback_handler();				// minuteurs de bacnet-stack
}

/* Minuteur de bacnet-stack (mstimer.h) : SysTick à 1 ms */
void mstimer_init(void){
	SysTick_Config(16000);					// HSI 16 MHz après reset
}

unsigned long mstimer_now(void){
	return ticks;
}

/* Pause de l'accès AT (acces-at.h) : le cœur dort entre deux interruptions */
void acces_at_pause(unsigned ms){
	uint32_t start = ticks;

	while((ticks - start) < ms){
		__WFI();
	}
}
