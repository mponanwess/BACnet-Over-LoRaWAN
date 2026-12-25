# 1. Qu'est-ce que c'est ?
Le nœud BACnet Over LoRaWAN sur une NUCLEO-F446RE, écrit comme STM32F446_FromScratch (registres et CMSIS). Le nœud est un Device BACnet relié au réseau par un LoRa-E5 ; son Binary Output 1 est la LED de la carte.

Il utilise la partie nœud de la librairie (lib/blll.c, lib/blll.h, lib/schc.c, lib/schc.h, lib/trame.c). L'accès au modem est [BACnetOverLoRaWAN/acces-at.c](BACnetOverLoRaWAN/acces-at.c) : le LoRa-E5 piloté en commandes AT.

Le Device a l'heure (Local_Time, Local_Date) : au réveil puis chaque jour, l'accès la demande au réseau LoRaWAN avec la trame suivante (DeviceTimeReq), en UTC ; une TimeSynchronization d'un client la remplace par l'heure locale. [BACnetOverLoRaWAN/horloge.c](BACnetOverLoRaWAN/horloge.c) la tient sur le Systick ; avant la première heure reçue, elle part du 1er janvier 1990 à 00:00:00 (ASHRAE 135-2020, 12.11). Le Systick suit l'oscillateur interne (HSI), sans quartz : l'horloge a avancé d'environ 2 700 ppm, près de 4 min par jour (mesure de 5 min) ; l'heure du réseau la recale chaque jour.

Le Device a aussi un Schedule 1 (PLANNING-1) qui commande la LED : [BACnetOverLoRaWAN/planning.c](BACnetOverLoRaWAN/planning.c), avec un planning hebdomadaire (Weekly_Schedule) et jusqu'à 8 jours particuliers (Exception_Schedule), profil SCHED-I-B (ASHRAE 135-2020, K.3.2). Un jour particulier vaut pour une date, une plage de dates, un motif (par exemple le dernier vendredi de chaque mois) ou les dates du Calendar 1 (CALENDRIER-1, [BACnetOverLoRaWAN/calendrier.c](BACnetOverLoRaWAN/calendrier.c), 16 dates au plus) ; le jour particulier en vigueur de plus haute priorité l'emporte sur la semaine (12.24.4). Le planning allume et éteint la LED aux heures données, sans échange radio. Le planning et le Calendar sont en RAM ; au démarrage, ils reçoivent un planning de démonstration : du lundi au vendredi, LED allumée de 08:00 à 18:00 ; Calendar 1 « Jours fériés à date fixe » (1/1, 1/5, 8/5, 14/7, 15/8, 1/11, 11/11, 25/12, de toute année) ; un jour particulier qui désigne ce Calendar, LED éteinte toute la journée, à la priorité la plus basse (16). Un client BACnet peut ensuite les réécrire.

[BACnetOverLoRaWAN/calendar_entry.c](BACnetOverLoRaWAN/calendar_entry.c) est une copie corrigée de celui de bacnet-stack 1.8.0, qui ne reconnaît pas toutes les dates de la norme : mois pairs ou impairs, dernier jour du mois, jours pairs ou impairs (20.2.12), semaines 7 à 9 d'un BACnetWeekNDay (21), plages de dates à une borne non précisée (12.1).

[BACnetOverLoRaWAN/h_noserv.c](BACnetOverLoRaWAN/h_noserv.c) en est une autre : une requête confirmée segmentée reçoit Abort SEGMENTATION_NOT_SUPPORTED, et non Reject (ASHRAE 135-2020, 5.4.5.1).

# 2. Matériel
	* PA5 : LED LD2 (Binary Output 1)
	* PA2 : USART2 TX, console (ST-LINK, 115200 bauds)
	* PA9 (D8) : USART1 TX, vers le RX du LoRa-E5 (9600 bauds)
	* PA10 (D2) : USART1 RX, depuis le TX du LoRa-E5
	* Systick Timer : 1 ms

Le LoRa-E5 utilise les clés LoRaWAN et le groupe multicast qu'il a en mémoire (étape 1 du README principal).

# 3. Compilation
1. Sur STM32CubeIDE : File > New > STM32 project > MCU Selector > STM32F446RET6 > Empty project.
2. Supprimer Src/main.c du projet (garder syscalls.c et sysmem.c).
3. Copier Inc/, Src/ et BACnetOverLoRaWAN/ dans le projet, puis blll.c, blll.h, schc.c, schc.h et trame.c du dossier lib/ de ce dépôt dans BACnetOverLoRaWAN/, et le dossier Drivers/ du dépôt https://github.com/SylvainMontagny/STM32F446_FromScratch.
4. Clic droit > "Add/remove include path..." sur Inc, BACnetOverLoRaWAN, Drivers/CMSIS/Device/ST/STM32F4xx/Include et Drivers/CMSIS/Include.
5. Project > Properties > C/C++ Build > Settings > MCU GCC Compiler > Preprocessor > Define symbols (-D) : ajouter BACNET_CONFIG_H et DEBUG_ENABLED=1.
6. Dans MCU Settings, cocher "Use float with scanf from newlib-nano (-u _scanf_float)".

Si un dossier est "exclude from build" : clic droit > Properties > C/C++ Build > décocher "Exclude resource from build".

Compiler puis flasher (Run). Les réglages (instance, nom, LED, heure) sont dans Inc/bacnet-config.h.
