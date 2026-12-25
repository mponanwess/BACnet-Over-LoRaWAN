/**
 * @file
 * @brief Écriture et lecture des trames BLLL.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stddef.h>
#include <string.h>

#include "blll.h"

uint16_t blll_trame_diffusion(uint8_t *trame, uint16_t taille_max,
    uint32_t vmac, const uint8_t *npdu, uint16_t npdu_longueur)
{
    uint32_t longueur = BLLL_ENTETE_DIFFUSION + (uint32_t)npdu_longueur;

    if (trame == NULL || npdu == NULL || vmac > BLLL_VMAC_MAX ||
        longueur > taille_max) {
        return 0;
    }
    trame[0] = BLLL_FONCTION_DIFFUSION;
    trame[1] = (uint8_t)(vmac >> 16);
    trame[2] = (uint8_t)(vmac >> 8);
    trame[3] = (uint8_t)vmac;
    memcpy(&trame[BLLL_ENTETE_DIFFUSION], npdu, npdu_longueur);
    return (uint16_t)longueur;
}

/* Même forme que la diffusion, seule la fonction change. Écrite ainsi, elle
   ne coûte rien au nœud, qui ne l'appelle pas. */
uint16_t blll_trame_descente_adressee(uint8_t *trame, uint16_t taille_max,
    uint32_t vmac, const uint8_t *npdu, uint16_t npdu_longueur)
{
    uint16_t longueur =
        blll_trame_diffusion(trame, taille_max, vmac, npdu, npdu_longueur);

    if (longueur != 0) {
        trame[0] = BLLL_FONCTION_ADRESSEE;
    }
    return longueur;
}

uint16_t blll_trame_adressee(uint8_t *trame, uint16_t taille_max,
    uint32_t vmac_source, uint32_t vmac_destination, const uint8_t *npdu,
    uint16_t npdu_longueur)
{
    uint32_t longueur = BLLL_ENTETE_ADRESSEE + (uint32_t)npdu_longueur;

    if (trame == NULL || npdu == NULL || vmac_source > BLLL_VMAC_MAX ||
        vmac_destination > BLLL_VMAC_MAX || longueur > taille_max) {
        return 0;
    }
    trame[0] = BLLL_FONCTION_ADRESSEE;
    trame[1] = (uint8_t)(vmac_source >> 16);
    trame[2] = (uint8_t)(vmac_source >> 8);
    trame[3] = (uint8_t)vmac_source;
    trame[4] = (uint8_t)(vmac_destination >> 16);
    trame[5] = (uint8_t)(vmac_destination >> 8);
    trame[6] = (uint8_t)vmac_destination;
    memcpy(&trame[BLLL_ENTETE_ADRESSEE], npdu, npdu_longueur);
    return (uint16_t)longueur;
}

uint16_t blll_trame_annonce(
    uint8_t *trame, uint16_t taille_max, uint32_t vmac, uint16_t ttl)
{
    if (trame == NULL || vmac > BLLL_VMAC_MAX ||
        BLLL_ANNONCE_TAILLE > taille_max) {
        return 0;
    }
    trame[0] = BLLL_FONCTION_ANNONCE;
    trame[1] = (uint8_t)(vmac >> 16);
    trame[2] = (uint8_t)(vmac >> 8);
    trame[3] = (uint8_t)vmac;
    trame[4] = (uint8_t)(ttl >> 8);
    trame[5] = (uint8_t)ttl;
    return BLLL_ANNONCE_TAILLE;
}

uint16_t blll_trame_lire_ttl(const uint8_t *trame)
{
    return (uint16_t)(((uint16_t)trame[4] << 8) | (uint16_t)trame[5]);
}

BLLL_LECTURE blll_trame_lire(const uint8_t *trame, uint16_t longueur,
    uint8_t *fonction, uint32_t *vmac, const uint8_t **npdu,
    uint16_t *npdu_longueur)
{
    uint32_t source;

    if (trame == NULL || longueur < BLLL_ENTETE_DESCENTE) {
        return BLLL_LECTURE_TROP_COURTE;
    }
    if (longueur > BLLL_TRAME_MAX) {
        return BLLL_LECTURE_TROP_LONGUE;
    }
    if (trame[0] != BLLL_FONCTION_ADRESSEE &&
        trame[0] != BLLL_FONCTION_DIFFUSION) {
        return BLLL_LECTURE_FONCTION_INCONNUE;
    }
    source = ((uint32_t)trame[1] << 16) | ((uint32_t)trame[2] << 8) |
        (uint32_t)trame[3];
    if (source > BLLL_VMAC_MAX) {
        return BLLL_LECTURE_VMAC_INVALIDE;
    }
    /* Un NPDU vide ne porte rien, et 0 veut dire « rien reçu » pour
       datalink_receive */
    if (longueur == BLLL_ENTETE_DESCENTE) {
        return BLLL_LECTURE_TROP_COURTE;
    }
    *fonction = trame[0];
    *vmac = source;
    *npdu = &trame[BLLL_ENTETE_DESCENTE];
    *npdu_longueur = (uint16_t)(longueur - BLLL_ENTETE_DESCENTE);
    return BLLL_LECTURE_OK;
}

static uint32_t lire_vmac(const uint8_t *octets)
{
    return ((uint32_t)octets[0] << 16) | ((uint32_t)octets[1] << 8) |
        (uint32_t)octets[2];
}

BLLL_LECTURE blll_trame_lire_montante(const uint8_t *trame, uint16_t longueur,
    uint8_t *fonction, uint32_t *source, uint32_t *destination,
    const uint8_t **npdu, uint16_t *npdu_longueur)
{
    uint32_t auteur;
    uint32_t vise = 0;
    uint16_t entete;

    if (trame == NULL || longueur < BLLL_ENTETE_DIFFUSION) {
        return BLLL_LECTURE_TROP_COURTE;
    }
    if (longueur > BLLL_TRAME_MAX) {
        return BLLL_LECTURE_TROP_LONGUE;
    }
    if (trame[0] == BLLL_FONCTION_ADRESSEE) {
        entete = BLLL_ENTETE_ADRESSEE;
    } else if (trame[0] == BLLL_FONCTION_DIFFUSION) {
        entete = BLLL_ENTETE_DIFFUSION;
    } else if (trame[0] == BLLL_FONCTION_ANNONCE) {
        entete = BLLL_ANNONCE_TAILLE;
    } else {
        return BLLL_LECTURE_FONCTION_INCONNUE;
    }
    auteur = lire_vmac(&trame[1]);
    if (auteur > BLLL_VMAC_MAX) {
        return BLLL_LECTURE_VMAC_INVALIDE;
    }
    /* Une annonce fait exactement 6 octets (U.2.10.1) ; les autres trames
       portent au moins 1 octet de NPDU, comme en descente */
    if (longueur < entete ||
        (trame[0] != BLLL_FONCTION_ANNONCE && longueur == entete)) {
        return BLLL_LECTURE_TROP_COURTE;
    }
    if (trame[0] == BLLL_FONCTION_ANNONCE && longueur > entete) {
        return BLLL_LECTURE_TROP_LONGUE;
    }
    if (trame[0] == BLLL_FONCTION_ADRESSEE) {
        vise = lire_vmac(&trame[1U + BLLL_VMAC_TAILLE]);
        if (vise > BLLL_VMAC_MAX) {
            return BLLL_LECTURE_VMAC_INVALIDE;
        }
        *destination = vise;
    }
    *fonction = trame[0];
    *source = auteur;
    if (trame[0] == BLLL_FONCTION_ANNONCE) {
        /* La durée T se lit par blll_trame_lire_ttl */
        *npdu = NULL;
        *npdu_longueur = 0;
    } else {
        *npdu = &trame[entete];
        *npdu_longueur = (uint16_t)(longueur - entete);
    }
    return BLLL_LECTURE_OK;
}
