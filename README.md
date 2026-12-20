# BACnet Over LoRaWAN

Une librairie pour [bacnet-stack](https://github.com/bacnet-stack/bacnet-stack) qui transporte BACnet sur LoRaWAN : des nœuds BACnet joints depuis un réseau BACnet/IP par un routeur, à travers un serveur LoRaWAN. Travail en cours.

	client BACnet/IP --BACnet/IP-- routeur BACnet --- serveur LoRaWAN --LoRaWAN-- nœud BACnet

# La librairie (lib/)

| Fichier | Rôle |
|---|---|
| blll.h, blll.c | côté nœud : la couche de liaison, les datalink_* de bacnet-stack |
| hub.h, hub.c | côté routeur : la fonction de hub, qui relie le routeur à tous les nœuds |
| hub-datalink.c | les datalink_* de bacnet-stack vers le hub, pour un client relié au hub sans routeur |
| trame.c | l'écriture et la lecture des trames, des deux côtés |

La librairie ne connaît ni le modem ni le serveur LoRaWAN : l'application fournit l'accès, avec les fonctions blll_acces_* côté nœud (blll.h) et blll_hub_acces_* côté routeur (hub.h).

# Exemples (examples/)

| Dossier | Contenu |
|---|---|
| stm32/STM32F446RET_NODE_BACNET_OVER_LORAWAN | un nœud sur microcontrôleur, avec un modem LoRaWAN piloté en commandes AT |
| pi/PI_ROUTER_BACNET_OVER_LORAWAN | un routeur BACnet/IP en conteneur Docker, relié au serveur LoRaWAN par MQTT |

Chaque exemple a son README.

# Licence
MIT (fichier LICENSE), sauf les dossiers bacnet/ des exemples : des fichiers de bacnet-stack 1.8.0 sous leurs licences d'origine, dont les textes sont dans bacnet/license.
