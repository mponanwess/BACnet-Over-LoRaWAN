# 1. Qu'est-ce que c'est ?
Le nœud BACnet Over LoRaWAN sur une NUCLEO-F446RE, écrit comme STM32F446_FromScratch (registres et CMSIS). Le nœud est un Device BACnet relié au réseau par un LoRa-E5 ; son Binary Output 1 est la LED de la carte.

Il utilise la partie nœud de la librairie (lib/blll.c, lib/blll.h, lib/schc.c, lib/schc.h, lib/trame.c). L'accès au modem est [BACnetOverLoRaWAN/acces-at.c](BACnetOverLoRaWAN/acces-at.c) : le LoRa-E5 piloté en commandes AT.

Le Device a l'heure (Local_Time, Local_Date) : au réveil, l'accès la demande au réseau LoRaWAN avec la première trame (DeviceTimeReq), en UTC ; une TimeSynchronization du routeur la remplace ensuite par l'heure locale. [BACnetOverLoRaWAN/horloge.c](BACnetOverLoRaWAN/horloge.c) la tient sur le Systick ; avant la première heure reçue, elle part du 1er janvier 1990 à 00:00:00 (ASHRAE 135-2020, 12.11). Le Systick suit l'oscillateur interne (HSI), sans quartz : l'horloge a avancé d'environ 2 700 ppm, près de 4 min par jour (mesure de 5 min) ; le routeur la recale chaque jour à 03:30.

Le Device a aussi un Schedule 1 (PLANNING-1) qui commande la LED : [BACnetOverLoRaWAN/planning.c](BACnetOverLoRaWAN/planning.c), un planning hebdomadaire (Weekly_Schedule) sans jours d'exception, profil SCHED-WS-I-B (ASHRAE 135-2020, K.3.8). Une fois écrit, il allume et éteint la LED aux heures données, sans échange radio. Il est en RAM et repart vide au redémarrage.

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

Compiler puis flasher (Run). Les réglages (instance, nom, LED, heure, planning) sont dans Inc/bacnet-config.h.
