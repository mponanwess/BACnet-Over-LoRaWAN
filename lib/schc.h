/**
 * @file
 * @brief Fragmentation SCHC de la BLLL : mode No-ACK de RFC 8724 (§8.4.1),
 * sans compression. Une trame BLLL qui tient dans une trame LoRaWAN part
 * telle quelle sur le FPort 22 ; plus grande, elle part en fragments sur le
 * FPort 20 en montée, 21 en descente. L'émetteur découpe, le récepteur
 * reconstitue ; ni l'un ni l'autre n'envoie rien : la BLLL et le hub les
 * appellent autour de leur accès.
 *
 * Ce profil n'est pas celui de RFC 9011 (ACK-on-Error en montée, ACK-Always
 * en descente adressée, §5.6) : il n'en reprend que les FPorts 20 et 21
 * (§5.2). RFC 9011 §5.2 demande d'implémenter au moins ses paramètres, ce
 * que la BLLL ne fait pas : une passerelle SCHC qui suit RFC 9011 lirait
 * mal ces fragments.
 *
 * Profil de la BLLL :
 * - paquet SCHC = RuleID 22 (non compressé), puis la trame BLLL (RFC 8724
 *   §7.2 ; RFC 9011 §5.1 : le FPort fait partie du message SCHC) ;
 * - en-tête d'un fragment, 1 octet : DTag sur 1 bit, puis FCN sur 7 bits ;
 *   le RuleID est le FPort ;
 * - FCN : index du fragment, de 0 à 126 depuis le premier, et 127 (All-1)
 *   pour le dernier ; le profil fixe le sens des valeurs autres que All-1
 *   (RFC 8724 §8.4.1) ;
 * - dernier fragment : l'en-tête, le RCS (CRC32 du paquet, §8.2.3, poids
 *   fort en premier), puis la dernière tuile ; chaque fragment porte une
 *   tuile d'au moins 1 octet (§8.4.1.1 ; mot L2 de 1 octet, RFC 9011 §5.6) ;
 * - DTag : différent entre deux paquets d'une même règle dont les envois
 *   peuvent se chevaucher (RFC 8724 §8.2.4) ; chaque émetteur le change à
 *   chaque paquet vers un même destinataire, et un fragment resté d'un
 *   paquet précédent est ignoré. Le hub tient un compteur par nœud et un
 *   pour le groupe : vu d'un nœud, deux paquets qui se suivent peuvent
 *   porter le même DTag (un adressé puis un de groupe, après un redémarrage
 *   du hub ou le remplacement de son entrée) ; ils ne se chevauchent pas
 *   (point suivant), §8.2.4 reste tenu ;
 * - jamais deux paquets fragmentés entrelacés vers un nœud dans le même
 *   sens, adressés ou de groupe (RFC 9011 §5.6) ;
 * - Inactivity Timer de 12 h (RFC 9011 §5.6.3) ;
 * - ni SCHC ACK ni Sender-Abort : un paquet incomplet est jeté, et BACnet
 *   renvoie le message entier (135-2020, 5.4.4).
 *
 * Portable comme le reste de la bibliothèque : C99, sans allocation
 * dynamique.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#ifndef SCHC_H
#define SCHC_H

#include <stdbool.h>
#include <stdint.h>

#include "blll.h"

/* Règles de fragmentation (RuleID = FPort, RFC 9011 §5.1 ; valeurs de
   RFC 9011 §5.2, un FPort par sens) */
#define BLLL_FPORT_FRAGMENT_MONTEE 20U
#define BLLL_FPORT_FRAGMENT_DESCENTE 21U

/* Paquet SCHC : le RuleID 22, puis la trame BLLL */
#define SCHC_PAQUET_MAX (1U + BLLL_TRAME_MAX)
/* En-tête d'un fragment : DTag et FCN */
#define SCHC_ENTETE 1U
/* RCS, dans le dernier fragment seulement */
#define SCHC_RCS 4U
/* FCN du dernier fragment (All-1) */
#define SCHC_FCN_DERNIER 0x7FU
/* Plus petit fragment que l'émetteur écrit : en-tête, RCS et une tuile
   d'un octet */
#define SCHC_FRAGMENT_MIN (SCHC_ENTETE + SCHC_RCS + 1U)
/* Inactivity Timer, en secondes : 12 h */
#define SCHC_INACTIVITE 43200U

/* Émetteur : un paquet à la fois */
typedef struct {
    uint8_t paquet[SCHC_PAQUET_MAX];
    /* longueur du paquet, 0 quand aucun n'est en cours */
    uint16_t longueur;
    /* octets du paquet déjà partis */
    uint16_t parti;
    /* tuile du dernier fragment écrit, en attente de schc_emetteur_parti */
    uint16_t tuile;
    uint32_t rcs;
    /* FCN du prochain fragment */
    uint8_t fcn;
    /* DTag du paquet en cours */
    uint8_t dtag;
} SCHC_EMETTEUR;

/* Récepteur : un paquet à la fois, donc un récepteur par nœud et par sens */
typedef struct {
    uint8_t paquet[SCHC_PAQUET_MAX];
    /* octets reçus du paquet */
    uint16_t longueur;
    /* secondes avant l'abandon du paquet en cours */
    uint16_t inactivite;
    /* FCN attendu */
    uint8_t fcn;
    /* DTag du paquet en cours */
    uint8_t dtag;
    bool en_cours;
} SCHC_RECEPTEUR;

/* Résultat d'un fragment reçu */
typedef enum {
    /* fragment ajouté, le paquet n'est pas complet */
    SCHC_RECU_EN_COURS = 0,
    /* dernier fragment, RCS bon : la trame BLLL est disponible */
    SCHC_RECU_COMPLET,
    /* fragment trop court, hors paquet, ou d'un autre DTag : le paquet en
       cours, s'il y en a un, n'est pas touché */
    SCHC_RECU_IGNORE,
    /* paquet jeté : fragment manquant, RCS faux, paquet trop long, ou
       règle inconnue */
    SCHC_RECU_JETE
} SCHC_RECU;

/**
 * @brief CRC32 du RCS : polynôme 0xEDB88320 (RFC 8724 §8.2.3), calculé
 * comme la FCS d'Ethernet, avec 0xFFFFFFFF au départ et en masque final.
 */
uint32_t schc_crc32(const uint8_t *octets, uint16_t longueur);

/** @brief Remet l'émetteur à zéro : aucun paquet en cours. */
void schc_emetteur_init(SCHC_EMETTEUR *e);

/**
 * @brief Commence un paquet : copie la trame BLLL derrière le RuleID 22,
 * calcule le RCS et change de DTag. Un paquet encore en cours est
 * abandonné.
 * @param trame la trame BLLL, de 1 à BLLL_TRAME_MAX octets
 * @return false si la trame est refusée ; l'émetteur n'est alors pas touché
 */
bool schc_emetteur_debut(
    SCHC_EMETTEUR *e, const uint8_t *trame, uint16_t longueur);

/**
 * @brief Écrit le prochain fragment, coupé à taille_max. Le premier porte
 * toujours le FCN 0, le dernier toujours le RCS et au moins un octet. Le
 * paquet n'avance qu'avec schc_emetteur_parti : un fragment que l'accès
 * n'a pas pris est réécrit au prochain appel, à l'identique si taille_max
 * n'a pas changé, recoupé sinon.
 * @param fragment tampon de sortie, d'au moins taille_max octets
 * @param taille_max taille permise à cet instant, au moins
 * SCHC_FRAGMENT_MIN
 * @return la longueur du fragment, ou 0 : aucun paquet en cours, taille_max
 * trop petite, ou plus de FCN libre pour finir le paquet à cette taille
 */
uint16_t schc_emetteur_fragment(
    SCHC_EMETTEUR *e, uint8_t *fragment, uint16_t taille_max);

/**
 * @brief Le fragment écrit est parti : le paquet avance. Après le dernier,
 * plus aucun paquet n'est en cours.
 */
void schc_emetteur_parti(SCHC_EMETTEUR *e);

/** @brief true tant que le paquet en cours a des fragments à envoyer. */
bool schc_emetteur_en_cours(const SCHC_EMETTEUR *e);

/**
 * @brief Abandonne le paquet en cours, sans Sender-Abort : le récepteur le
 * jettera au début du suivant, qui aura un autre DTag.
 */
void schc_emetteur_abandon(SCHC_EMETTEUR *e);

/** @brief Remet le récepteur à zéro : aucun paquet en cours. */
void schc_recepteur_init(SCHC_RECEPTEUR *r);

/**
 * @brief Prend un fragment reçu sur le FPort de fragmentation de son sens.
 * - FCN 0 : un nouveau paquet commence ; l'incomplet est jeté.
 * - FCN attendu, même DTag : la tuile est ajoutée.
 * - Autre FCN, même DTag : il manque un fragment, le paquet est jeté.
 * - Autre DTag, ou aucun paquet en cours : le fragment est ignoré.
 * - FCN 127, même DTag : le RCS est vérifié ; paquet livré ou jeté.
 * @param trame [out] pour SCHC_RECU_COMPLET seulement : la trame BLLL,
 * dans le récepteur, valable jusqu'au fragment suivant
 * @param trame_longueur [out] pour SCHC_RECU_COMPLET seulement
 */
SCHC_RECU schc_recepteur_fragment(SCHC_RECEPTEUR *r, const uint8_t *fragment,
    uint16_t longueur, const uint8_t **trame, uint16_t *trame_longueur);

/**
 * @brief Inactivity Timer, à appeler avec les secondes écoulées, comme
 * blll_maintenance_timer : un paquet sans fragment depuis
 * SCHC_INACTIVITE secondes est jeté (RFC 8724 §8.4.1.2).
 */
void schc_recepteur_minuterie(SCHC_RECEPTEUR *r, uint16_t secondes);

#endif
