# 1. Qu'est-ce que c'est ?
Le routeur BACnet Over LoRaWAN sur un Raspberry Pi : BACnet/IP sur le port Ethernet (réseau 1), les nœuds LoRaWAN par l'application TTN (réseau 2). Yabe, sur un PC branché au port Ethernet, voit le routeur (Device 9001) et les nœuds derrière lui.

Il utilise la partie routeur de la librairie (lib/hub.c, lib/hub.h, lib/blll.h, lib/schc.c, lib/schc.h, lib/trame.c). L'accès au serveur LoRaWAN est [BACnetOverLoRaWAN/acces-ttn.c](BACnetOverLoRaWAN/acces-ttn.c) : The Things Network par MQTT. Pour un autre serveur LoRaWAN, remplacer ce fichier.

Il ne donne pas l'heure aux nœuds par défaut : c'est le rôle d'un client ou d'un hyperviseur (TimeSynchronization), et les nœuds la demandent aussi au réseau LoRaWAN. Avec `-DROUTEUR_HEURE=1` ajouté à la commande gcc du Dockerfile, il la donne à leur arrivée puis chaque jour à 03:30, dans le fuseau de TZ (Europe/Paris par défaut, ROUTEUR_TZ dans .env pour un autre).

# 2. Prérequis
	* Docker sur le Pi, et un accès à Internet
	* le PC relié au Pi par un câble Ethernet, dans le même sous-réseau

# 3. Démarrage
1. Cloner ce dépôt sur le Pi et se placer dans ce dossier (examples/pi/PI_ROUTER_BACNET_OVER_LORAWAN).
2. Créer le fichier .env à côté de compose.yaml :

		TTN_MQTT_HOST=eu1.cloud.thethings.network
		TTN_MQTT_USER=<application>@ttn
		TTN_API_KEY=<clé d'API de l'application>
		TTN_GROUPE=<ID de l'appareil multicast>
		TTN_PASSERELLE=<ID de la passerelle qui l'émet>

	Les deux dernières lignes vont ensemble et sont facultatives : avec elles, une diffusion part en un seul downlink multicast (étape 1 du README principal) ; le serveur ne sait pas quelle passerelle atteint les membres du groupe, il faut la nommer. Sans elles, une copie part vers chaque nœud déjà entendu.

3. Lancer : `docker compose up -d --build`
4. Logs : `docker logs -f routeur`

# 4. Yabe
Sur le PC : Add device > BACnet/IP sur l'adresse Ethernet du PC. Mettre le délai de Yabe à 60 s (Options > Settings > DefaultTimeout = 60000) : un nœud répond en quelques secondes en DR5, en jusqu'à 45 s en DR0. Avec le groupe multicast, un Who-Is trouve tous les nœuds ; sans lui, un nœud n'apparaît qu'après sa première trame (I-Am du démarrage).
