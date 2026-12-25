# BACnet Over LoRaWAN

Une librairie pour [bacnet-stack](https://github.com/bacnet-stack/bacnet-stack) qui transporte BACnet sur LoRaWAN : des nœuds BACnet joints depuis un réseau BACnet/IP par un routeur, à travers un serveur LoRaWAN. Travail en cours.

	client BACnet/IP --BACnet/IP-- routeur BACnet --- serveur LoRaWAN --LoRaWAN-- nœud BACnet

Auteur : mponanwess, étudiant (mponanwess@icloud.com). Une question, une idée, une proposition de collaboration, de stage ou d'emploi : écris-moi.

# La librairie (lib/)

| Fichier | Rôle |
|---|---|
| blll.h, blll.c | côté nœud : la couche de liaison, les datalink_* de bacnet-stack |
| hub.h, hub.c | côté routeur : la fonction de hub, qui relie le routeur à tous les nœuds |
| hub-datalink.c | les datalink_* de bacnet-stack vers le hub, pour un client relié au hub sans routeur |
| trame.c | l'écriture et la lecture des trames, des deux côtés |
| schc.h, schc.c | la fragmentation SCHC (RFC 8724, mode No-ACK) des trames trop grandes pour un message LoRaWAN, des deux côtés |

La librairie ne connaît ni le modem ni le serveur LoRaWAN : l'application fournit l'accès, avec les fonctions blll_acces_* côté nœud (blll.h) et blll_hub_acces_* côté routeur (hub.h).

# Exemples (examples/)

| Dossier | Contenu |
|---|---|
| stm32/STM32F446RET_NODE_BACNET_OVER_LORAWAN | un nœud sur microcontrôleur, avec un modem LoRaWAN piloté en commandes AT |
| pi/PI_ROUTER_BACNET_OVER_LORAWAN | un routeur BACnet/IP en conteneur Docker, relié au serveur LoRaWAN par MQTT |

Chaque exemple a son README.

## Tester la chaîne complète

### Objectif

```mermaid
flowchart LR
    subgraph R1["Réseau BACnet 1 : BACnet/IP"]
        CLIENT["PC<br/>Yabe"]
    end
    ROUTER["Raspberry Pi<br/>routeur BACnet<br/>Device 9001"]
    subgraph R2["Réseau BACnet 2 : BACnet Over LoRaWAN"]
        NS["Serveur LoRaWAN<br/>The Things Stack"]
        GW["Passerelle<br/>LoRaWAN"]
        LORA["Modem<br/>LoRa-E5"]
        STM["NUCLEO-F446RE<br/>nœud BACnet Device 1<br/>LED = Binary Output 1"]
    end

    CLIENT <-->|"Ethernet"| ROUTER
    ROUTER <-->|"MQTT (Internet)"| NS
    NS <-->|"Internet"| GW
    GW <-->|"radio LoRa 868 MHz"| LORA
    LORA <-->|"UART, commandes AT"| STM

    style STM fill:#e5f1ff,stroke:#0755b8,stroke-width:2px,color:#003b80
    style LORA fill:#eeeaff,stroke:#3020a0,stroke-width:2px,color:#17105c
    style GW fill:#e8f8e8,stroke:#168020,stroke-width:2px,color:#075b12
    style NS fill:#fff0df,stroke:#df6500,stroke-width:2px,color:#813600
    style ROUTER fill:#e3faff,stroke:#00a4bd,stroke-width:2px,color:#006b7c
    style CLIENT fill:#eaffdf,stroke:#328000,stroke-width:2px,color:#205500
```

Le routeur relie deux réseaux BACnet : le réseau 1, en BACnet/IP sur Ethernet, et le réseau 2, BACnet Over LoRaWAN. Sur le réseau 2, les seuls appareils BACnet sont le routeur et le nœud ; le serveur, la passerelle et le modem transportent leurs trames. Le nœud y a l'adresse 00:00:01, son numéro d'instance sur 3 octets.

À la fin du test, Yabe voit le routeur (Device 9001) et, derrière lui, le nœud (Device 1). Il lit les propriétés du nœud et allume sa LED en écrivant son Binary Output 1. Chaque demande de Yabe descend jusqu'au nœud par le routeur, le serveur, la passerelle et le modem, et la réponse remonte par le même chemin.

### Prérequis

- Matériel : une carte NUCLEO-F446RE, un module LoRa-E5, un Raspberry Pi (essayé sur un Pi 4) avec un accès à Internet, un PC, et une passerelle LoRaWAN à portée du module, reliée au serveur.
- Logiciels : STM32CubeIDE et Yabe sur le PC, un terminal série pour les commandes AT, Docker sur le Pi.
- Un compte sur un serveur The Things Stack, par exemple The Things Network (TTN).
- Le PC relié au Pi par un câble Ethernet, dans le même sous-réseau.

### Étape 1 : enregistrer le nœud sur le serveur LoRaWAN

But : que le serveur accepte le join du module et transmette ses trames au routeur.

1. Brancher le LoRa-E5 en USB (9600 bauds) et lire ses informations :

	| Commande | Donne |
	|---|---|
	| AT+ID | le DevEui et l'AppEui (JoinEUI) |
	| AT+LW=VER | la version LoRaWAN (V103 = 1.0.3) |

2. Sur le serveur, créer une application, puis une clé d'API qui peut lire le trafic de l'application et envoyer des downlinks. Le routeur s'en sert à l'étape 2.
3. Enregistrer le module dans l'application :
	* Frequency plan : Europe 863-870 MHz ;
	* LoRaWAN version : celle donnée par AT+LW=VER, avec les Regional Parameters correspondants (pour 1.0.3 : RP001 Regional Parameters 1.0.3 revision A) ;
	* activation OTAA, avec la classe C ;
	* DevEUI et JoinEUI : ceux donnés par AT+ID ; AppKey : la clé déjà présente dans le module.
4. Pour la découverte (Who-Is), créer dans l'application un appareil multicast, en ABP et en classe C. Il doit utiliser la RX2 des nœuds (LoRaWAN TS001-1.0.4 §15) : chez TTN, régler ses Custom MAC settings sur Rx2 data rate index 3 et Rx2 frequency 869,525 MHz, puis faire « Reset session and MAC state ». Noter son ID, son DevAddr et ses deux clés de session.
5. Écrire ce groupe dans chaque module : `AT+LW=MC,ON,"<DevAddr>","<NwkSKey>","<AppSKey>",0`. Le module le garde, même hors tension ; `AT+LW=MC` le relit.

Sans groupe, le routeur envoie une copie de chaque diffusion à chaque nœud qu'il a déjà entendu.

Le nœud règle lui-même le module à son démarrage (OTAA, EU868, classe C) et lance le join.

Résultat attendu : le module figure dans la liste des appareils de l'application.

### Étape 2 : démarrer le routeur

But : relier le réseau BACnet/IP au serveur LoRaWAN.

Suivre le [README du routeur](examples/pi/PI_ROUTER_BACNET_OVER_LORAWAN/README.md), avec le nom de l'application et la clé d'API de l'étape 1.

Résultat attendu :
- `docker logs routeur` affiche `connecté à <serveur>:8883`, puis `abonné à v3/…` ;
- Yabe voit le Device 9001 (routeur-9001).

Avec le groupe, l'ordre de démarrage n'a pas d'importance : un Who-Is atteint tous les nœuds. Sans groupe, démarrer le routeur avant le nœud : il n'apprend un nœud que sur une trame de celui-ci.

### Étape 3 : câbler et programmer le nœud

But : mettre en route le nœud BACnet et le faire rejoindre le réseau LoRaWAN.

| NUCLEO-F446RE | LoRa-E5 |
|---|---|
| 3V3 | VCC |
| GND | GND |
| D8 (PA9, TX) | RX |
| D2 (PA10, RX) | TX |

Compiler et programmer la carte en suivant le [README du nœud](examples/stm32/STM32F446RET_NODE_BACNET_OVER_LORAWAN/README.md).

Résultat attendu :
- sur la console de la carte (port série du ST-LINK, 115200 bauds) : `acces-at: join obtenu`, ou `join déjà fait` si le module était déjà joint, puis l'envoi de la première trame (`heure demandée`) et, après son acquittement, `acces-at: heure du réseau … UTC` ;
- sur le serveur : le join accepté, puis une trame sur le FPort 22 ;
- dans les journaux du routeur : `blll-hub: 000001 appris`.

### Étape 4 : tester depuis Yabe

But : interroger le nœud et piloter sa LED depuis le réseau BACnet/IP.

1. Relancer une découverte (Who-Is) dans Yabe : le Device 1 (NOEUD-STM32F446RET-1) apparaît derrière le routeur.
2. Ouvrir le Device 1 : Yabe lit ses objets, dont le Binary Output 1 (LED-LD2).
3. Écrire la Present_Value du Binary Output 1 : active allume la LED LD2, inactive l'éteint.
4. Lire Local_Time et Local_Date du Device 1 : l'heure UTC du réseau LoRaWAN, ou l'heure locale d'un client qui l'a donnée (TimeSynchronization).
5. Écrire le Weekly_Schedule du Schedule 1 (PLANNING-1), avec les valeurs 0 et 1 : la LED s'allume et s'éteint aux heures écrites, sans échange radio (essayé avec bacwp de bacnet-stack, pas encore avec Yabe).
6. Écrire des jours particuliers (Exception_Schedule du Schedule 1) et les dates du Calendar 1 (CALENDRIER-1, Date_List) : pendant un jour particulier, ses heures l'emportent sur la semaine (essayé avec un outil d'encodage écrit pour l'essai ; bacwp ne sait pas écrire ces valeurs, et pas encore avec Yabe).

Un échange prend quelques secondes en DR5, mais une réponse en plusieurs fragments peut demander jusqu'à 45 s en DR0 : régler le délai de Yabe à 60 s (Options > Settings > DefaultTimeout = 60000).

### Limites actuelles

- Sans groupe multicast, le routeur n'apprend un nœud que sur une trame de ce nœud. Après un redémarrage du routeur, le nœud reste invisible jusqu'à sa prochaine trame : redémarrer le nœud, ou attendre son annonce, qu'il envoie après 2 h sans trame.
- Au démarrage, le routeur envoie ses messages réseau (I-Am-Router-To-Network, Network-Number-Is) avant d'être connecté au serveur : ceux du réseau 2 sont perdus.
- Le routeur ne donne pas l'heure aux nœuds par défaut : c'est le rôle d'un client ou d'un hyperviseur (TimeSynchronization). Un nœud demande l'heure UTC au réseau LoRaWAN à son réveil, puis chaque jour.
- Le planning et le Calendar du nœud sont en mémoire vive : au redémarrage du nœud, ce qui a été écrit est perdu et le planning de démonstration revient (du lundi au vendredi, LED allumée de 08:00 à 18:00, éteinte les jours fériés à date fixe).

# Licence
Copyright (C) 2026 mponanwess <mponanwess@icloud.com>

Comme le cœur de bacnet-stack : GPL-2.0-or-later avec l'exception GCC 2.0 (fichiers LICENSE et LICENSE-GCC-exception-2.0), indiquée dans l'en-tête de chaque fichier (SPDX).
- Qui modifie ces fichiers et les distribue doit le faire sous la même licence, avec le code source et en gardant les mentions de copyright.
- Un programme qui les lie peut être distribué sans restriction venant d'eux : le reste du programme peut rester fermé.

Les fichiers repris de bacnet-stack 1.8.0 gardent leur licence d'origine, donnée dans leur en-tête : les dossiers bacnet/ des exemples (textes dans bacnet/license), bip-init.c, datetime-init.c et bacport.h de l'exemple Pi, copiés tels quels, et les copies modifiées des exemples (device.c, netport.c, h_rpm.c, h_rp.c, main.c et noeud.c en MIT ; calendar_entry.c en GPL-2.0-or-later avec l'exception GCC).
