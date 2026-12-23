/**
 * @file
 * @brief Fragmentation SCHC de la BLLL, mode No-ACK sans compression : le
 * profil est décrit dans schc.h.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "bacnet/basic/sys/debug.h"

#include "schc.h"

uint32_t schc_crc32(const uint8_t *octets, uint16_t longueur)
{
    uint32_t crc = 0xFFFFFFFFUL;
    uint16_t i;
    unsigned bit;

    for (i = 0; i < longueur; i++) {
        crc ^= octets[i];
        for (bit = 0; bit < 8U; bit++) {
            crc = (crc & 1UL) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
        }
    }
    return crc ^ 0xFFFFFFFFUL;
}

void schc_emetteur_init(SCHC_EMETTEUR *e)
{
    memset(e, 0, sizeof(*e));
}

bool schc_emetteur_debut(
    SCHC_EMETTEUR *e, const uint8_t *trame, uint16_t longueur)
{
    if (trame == NULL || longueur == 0 || longueur > BLLL_TRAME_MAX) {
        return false;
    }
    e->paquet[0] = BLLL_FPORT_NON_COMPRESSE;
    memcpy(&e->paquet[1], trame, longueur);
    e->longueur = (uint16_t)(longueur + 1U);
    e->parti = 0;
    e->tuile = 0;
    e->fcn = 0;
    e->dtag ^= 1U;
    e->rcs = schc_crc32(e->paquet, e->longueur);
    return true;
}

uint16_t schc_emetteur_fragment(
    SCHC_EMETTEUR *e, uint8_t *fragment, uint16_t taille_max)
{
    uint16_t reste;
    uint16_t tuile;

    e->tuile = 0;
    if (e->longueur == 0 || fragment == NULL ||
        taille_max < SCHC_FRAGMENT_MIN) {
        return 0;
    }
    reste = (uint16_t)(e->longueur - e->parti);
    /* Le dernier, quand le reste tient avec le RCS ; jamais en premier,
       pour que tout paquet commence par le FCN 0 */
    if (e->fcn != 0 && SCHC_ENTETE + SCHC_RCS + reste <= taille_max) {
        fragment[0] = (uint8_t)((e->dtag << 7) | SCHC_FCN_DERNIER);
        fragment[1] = (uint8_t)(e->rcs >> 24);
        fragment[2] = (uint8_t)(e->rcs >> 16);
        fragment[3] = (uint8_t)(e->rcs >> 8);
        fragment[4] = (uint8_t)e->rcs;
        memcpy(&fragment[SCHC_ENTETE + SCHC_RCS], &e->paquet[e->parti], reste);
        e->tuile = reste;
        return (uint16_t)(SCHC_ENTETE + SCHC_RCS + reste);
    }
    /* Les FCN 0 à 126 sont pris : le reste devait tenir dans le dernier */
    if (e->fcn == SCHC_FCN_DERNIER) {
        debug_printf("schc: plus de FCN libre, %u octets restent pour des "
                     "fragments de %u octets\n",
            (unsigned)reste, (unsigned)taille_max);
        return 0;
    }
    /* Un fragment ordinaire laisse au moins un octet au dernier ; ici, le
       reste vaut au moins 2 octets */
    tuile = (uint16_t)(taille_max - SCHC_ENTETE);
    if (tuile > reste - 1U) {
        tuile = (uint16_t)(reste - 1U);
    }
    fragment[0] = (uint8_t)((e->dtag << 7) | e->fcn);
    memcpy(&fragment[SCHC_ENTETE], &e->paquet[e->parti], tuile);
    e->tuile = tuile;
    return (uint16_t)(SCHC_ENTETE + tuile);
}

void schc_emetteur_parti(SCHC_EMETTEUR *e)
{
    if (e->longueur == 0 || e->tuile == 0) {
        return;
    }
    e->parti = (uint16_t)(e->parti + e->tuile);
    e->tuile = 0;
    if (e->parti >= e->longueur) {
        /* Le dernier fragment est parti */
        e->longueur = 0;
    } else {
        e->fcn++;
    }
}

bool schc_emetteur_en_cours(const SCHC_EMETTEUR *e)
{
    return e->longueur != 0;
}

void schc_emetteur_abandon(SCHC_EMETTEUR *e)
{
    e->longueur = 0;
    e->tuile = 0;
}

void schc_recepteur_init(SCHC_RECEPTEUR *r)
{
    memset(r, 0, sizeof(*r));
}

static void abandonner(SCHC_RECEPTEUR *r)
{
    r->en_cours = false;
    r->longueur = 0;
    r->inactivite = 0;
}

SCHC_RECU schc_recepteur_fragment(SCHC_RECEPTEUR *r, const uint8_t *fragment,
    uint16_t longueur, const uint8_t **trame, uint16_t *trame_longueur)
{
    uint8_t dtag;
    uint8_t fcn;
    const uint8_t *tuile;
    uint16_t tuile_longueur;
    uint32_t rcs = 0;

    if (fragment == NULL || longueur < SCHC_ENTETE + 1U) {
        debug_printf("schc: fragment de %u octets, sans tuile, ignoré\n",
            (unsigned)longueur);
        return SCHC_RECU_IGNORE;
    }
    dtag = (uint8_t)(fragment[0] >> 7);
    fcn = (uint8_t)(fragment[0] & SCHC_FCN_DERNIER);
    tuile = &fragment[SCHC_ENTETE];
    tuile_longueur = (uint16_t)(longueur - SCHC_ENTETE);
    if (fcn == 0) {
        if (r->en_cours) {
            debug_printf("schc: nouveau paquet, l'incomplet de %u octets "
                         "(FCN %u attendu) est jeté\n",
                (unsigned)r->longueur, (unsigned)r->fcn);
        }
        r->en_cours = true;
        r->dtag = dtag;
        r->fcn = 0;
        r->longueur = 0;
    } else if (!r->en_cours) {
        debug_printf("schc: FCN %u hors paquet, ignoré\n", (unsigned)fcn);
        return SCHC_RECU_IGNORE;
    } else if (dtag != r->dtag) {
        /* Resté d'un paquet précédent : le paquet en cours continue */
        debug_printf("schc: FCN %u du DTag %u, paquet en cours sur le DTag "
                     "%u, ignoré\n",
            (unsigned)fcn, (unsigned)dtag, (unsigned)r->dtag);
        return SCHC_RECU_IGNORE;
    }
    if (fcn == SCHC_FCN_DERNIER) {
        if (tuile_longueur < SCHC_RCS + 1U) {
            debug_printf("schc: dernier fragment de %u octets, sans tuile, "
                         "paquet jeté\n",
                (unsigned)longueur);
            abandonner(r);
            return SCHC_RECU_JETE;
        }
        rcs = ((uint32_t)tuile[0] << 24) | ((uint32_t)tuile[1] << 16) |
            ((uint32_t)tuile[2] << 8) | (uint32_t)tuile[3];
        tuile += SCHC_RCS;
        tuile_longueur = (uint16_t)(tuile_longueur - SCHC_RCS);
    } else if (fcn != r->fcn) {
        debug_printf("schc: FCN %u attendu, %u reçu, paquet jeté\n",
            (unsigned)r->fcn, (unsigned)fcn);
        abandonner(r);
        return SCHC_RECU_JETE;
    }
    if (tuile_longueur > SCHC_PAQUET_MAX - r->longueur) {
        debug_printf("schc: paquet de plus de %u octets, jeté\n",
            (unsigned)SCHC_PAQUET_MAX);
        abandonner(r);
        return SCHC_RECU_JETE;
    }
    memcpy(&r->paquet[r->longueur], tuile, tuile_longueur);
    r->longueur = (uint16_t)(r->longueur + tuile_longueur);
    if (fcn != SCHC_FCN_DERNIER) {
        r->fcn++;
        r->inactivite = SCHC_INACTIVITE;
        return SCHC_RECU_EN_COURS;
    }
    /* Dernier fragment : la reconstitution s'arrête, bonne ou non */
    r->en_cours = false;
    r->inactivite = 0;
    if (schc_crc32(r->paquet, r->longueur) != rcs) {
        debug_printf("schc: RCS faux, paquet de %u octets jeté\n",
            (unsigned)r->longueur);
        return SCHC_RECU_JETE;
    }
    if (r->paquet[0] != BLLL_FPORT_NON_COMPRESSE) {
        debug_printf("schc: règle %u inconnue, paquet jeté\n",
            (unsigned)r->paquet[0]);
        return SCHC_RECU_JETE;
    }
    if (trame != NULL) {
        *trame = &r->paquet[1];
    }
    if (trame_longueur != NULL) {
        *trame_longueur = (uint16_t)(r->longueur - 1U);
    }
    debug_printf("schc: paquet reconstitué, trame de %u octets\n",
        (unsigned)(r->longueur - 1U));
    return SCHC_RECU_COMPLET;
}

void schc_recepteur_minuterie(SCHC_RECEPTEUR *r, uint16_t secondes)
{
    if (!r->en_cours) {
        return;
    }
    if (r->inactivite > secondes) {
        r->inactivite = (uint16_t)(r->inactivite - secondes);
        return;
    }
    debug_printf("schc: %u s sans fragment, paquet incomplet de %u octets "
                 "jeté\n",
        (unsigned)SCHC_INACTIVITE, (unsigned)r->longueur);
    abandonner(r);
}
