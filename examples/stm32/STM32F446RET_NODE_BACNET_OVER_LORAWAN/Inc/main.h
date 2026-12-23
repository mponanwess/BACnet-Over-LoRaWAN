/**
 * @file
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#ifndef MAIN_H_
#define MAIN_H_

	#define OUTPUT_MODE	1
	#define ALT_MODE 	2

	void GPIO_Init(void);
	void USART2_Init(void);
	int noeud_main(int argc, char *argv[]);		// BACnetOverLoRaWAN/noeud.c

#endif
