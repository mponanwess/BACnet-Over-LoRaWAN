/**
 * @file
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
/* Réglages de bacnet-stack et du nœud pour cette carte. bacnet/config.h
   inclut ce fichier quand le symbole BACNET_CONFIG_H est défini dans le
   projet (config.h:16-18). */
#ifndef BACNET_CONFIG_LOCAL_H_
#define BACNET_CONFIG_LOCAL_H_

	/* bacnet-stack : la liaison est la BLLL (BACDL_CUSTOM, sans datalink.c),
	   Max_APDU de 480 octets, aucune requête confirmée émise, révision 22 */
	#define BACDL_CUSTOM
	#define BACDL_NONE
	#define MAX_APDU					480
	#define MAX_TSM_TRANSACTIONS		0
	#define BACNET_PROTOCOL_REVISION	22
	/* Les logs sur la console (DEBUG_ENABLED=1) sont un symbole du projet :
	   debug.c le teste avant d'inclure config.h (debug.c:11-19) */

	/* Le Device : instance et nom uniques sur tout l'interréseau (12.1.1.4) */
	#define NOEUD_INSTANCE				"1"
	#define NOEUD_NOM					"NOEUD-STM32F446RET-1"
	#define NOEUD_MODELE				"NUCLEO-F446RE"

	/* L'heure du Device (Local_Time, Local_Date, TimeSynchronization) :
	   demandée au réseau LoRaWAN au réveil, tenue par horloge.c */
	#define NOEUD_HEURE

	/* Le Binary Output 1 : la LED verte LD2 (PA5) */
	#define SORTIE_NOM					"LED-LD2"
	#define SORTIE_DESCRIPTION			"LED verte utilisateur LD2 (PA5)"
	#define SORTIE_TEXTE_ACTIF			"ALLUMEE"
	#define SORTIE_TEXTE_INACTIF		"ETEINTE"

	/* Nom du port du LoRa-E5 dans les logs de l'accès AT */
	#define ACCES_AT_PORT				"USART1"

#endif
