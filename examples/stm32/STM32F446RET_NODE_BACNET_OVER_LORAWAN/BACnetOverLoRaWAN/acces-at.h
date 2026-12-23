/**
 * @file
 * @brief Accès AT : ce que la plate-forme fournit à acces-at.c, en plus du
 * port série du LoRa-E5 (serial.h de lora-modem) et de l'horloge de
 * bacnet-stack (mstimer_now).
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#ifndef ACCES_AT_H
#define ACCES_AT_H

/**
 * @brief Attend environ ms millisecondes sans occuper le processeur, entre
 * deux tours de blll_acces_task. Sur microcontrôleur, l'attente d'une
 * interruption (WFI) suffit.
 */
void acces_at_pause(unsigned ms);

#endif
