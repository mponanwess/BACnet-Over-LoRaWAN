# BACnet Over LoRaWAN

BACnet → LoRaWAN : problèmes, solution et résultats attendus.

## Problèmes

Un automate BACnet doit envoyer ses données vers un serveur LoRaWAN, par exemple un schedule. Deux obstacles l'en empêchent :

1. L'automate ne parle pas LoRaWAN : la norme BACnet ne définit pas cette liaison.
2. Une trame BACnet complète, avec ses en-têtes, dépasse vite ce que LoRaWAN peut transporter.

La question devient : comment faire passer par LoRaWAN le contenu utile d'un objet BACnet, sans transporter la trame BACnet entière ?

## Contraintes

La solution se construit à partir de quatre contraintes :

| Contrainte | Conséquence pour la solution |
|---|---|
| Un message LoRaWAN porte au plus [51 octets de charge utile de SF10 à SF12](https://www.thethingsnetwork.org/docs/lorawan/regional-parameters/eu868/) | Ne transmettre que l'essentiel, et découper un message trop long, comme un schedule chargé |
| Le temps d'émission est limité par la réglementation et par les réseaux | Envoyer surtout sur changement, avec un rafraîchissement lent, et regrouper les valeurs ; une liaison faible réduit encore le nombre de messages |
| L'automate ne doit pas être modifié | Passer uniquement par les services BACnet standards de l'automate |
| Le COV standard est optionnel et ne couvre que certains objets et certaines propriétés (ASHRAE 135-2020, clause 13.1) | Relire régulièrement les valeurs non couvertes et les comparer à la dernière version envoyée |

## Solutions existantes

Quatre familles de solutions existent, mais aucune ne fait passer les objets d'un automate BACnet existant par LoRaWAN sans transporter la trame entière.

| Solution | Principe | Limite pour ce problème |
|---|---|---|
| Routeur 4G sur chaque site | L'automate garde BACnet/IP et sort par le réseau mobile | Un modem et un abonnement par site, lourd pour une flotte de centaines de sites |
| Tunnel SCHC ([TS010](https://resources.lora-alliance.org/home/ts010-1-0-0-ipv6-adaptation-layer), [Acklio](https://resources.lora-alliance.org/whitepapers/augmenting-bacnet-with-lorawan-wireless-iot)) | La trame BACnet/IP traverse LoRaWAN, ses en-têtes IP compressés | Le message BACnet passe tel quel ; il faut SCHC aux deux bouts ; aucun déploiement BACnet publié trouvé |
| Passerelles LoRaWAN-BACnet ([RAK7437](https://docs.rakwireless.com/product-categories/wisgate/rak7437/overview/), [Milesight](https://www.milesight.com/iot/blog/lorawan-bacnet-technical-integration-bms), [MultiTech](https://multitech.com/?p=69296), [LoRaBAC](https://flows.nodered.org/node/@montagny/node-red-contrib-lorawan-bacnet)) | Les équipements LoRaWAN apparaissent comme des objets BACnet dans la GTB ; LoRaBAC commande aussi des actionneurs par downlink | LoRaWAN y relie des équipements à la GTB du site, mais l'automate reste en IP : ses propres objets ne partent pas par LoRaWAN vers un site distant. Un profil par type d'équipement |
| Convertisseur de terrain Modbus ([Dragino RS485-LN](https://docs.dragino.com/docs/LoRaWAN-End-Node/io-controllers-sensor-nodes/rs485-ln/)) | Un boîtier interroge l'équipement sur place et envoie les valeurs par LoRaWAN | Modbus seulement ; chaque commande et sa règle de traitement se configurent à la main |

## L'idée : un pont de traduction sur le terrain

Le pont se place à côté de l'automate et fait la traduction en trois temps :

1. il lit l'objet dans l'automate, en BACnet ;
2. il n'en garde que l'essentiel : quel objet, quelle propriété, quelle valeur ;
3. il envoie ce contenu par LoRaWAN, et le serveur LoRaWAN le décode.

```mermaid
flowchart LR
    A["Automate BACnet<br/>objets BACnet<br/>ex. un schedule"] -- "BACnet/IP" --> P["Pont de traduction<br/>lit l'objet en BACnet<br/>garde l'essentiel<br/>l'envoie par LoRaWAN"]
    P -- "LoRaWAN<br/>contenu utile" --> S["Serveur LoRaWAN<br/>reçoit le message<br/>et le décode"]
```

Seul le pont parle les deux protocoles : l'automate reste un automate BACnet standard, et le serveur LoRaWAN reçoit un message qu'il sait décoder.

## Arguments pour cette approche

Quatre arguments justifient un pont de traduction plutôt qu'une solution existante :

1. **LoRaWAN plutôt que la 4G :** quelques gateways et une seule connexion Internet peuvent suffire pour toute une flotte de sites.
2. **Traduire plutôt que tunneliser :** n'envoyer que l'objet, la propriété et la valeur réduit la taille des messages, sans pile SCHC à installer aux deux bouts.
3. **L'automate lui-même sur LoRaWAN :** les passerelles relient des équipements LoRaWAN à la GTB du site ; ici, le pont placé à côté de l'automate fait partir ses propres objets par LoRaWAN, et l'automate reste un automate BACnet standard.
4. **Sans profil par équipement :** la trame porte l'identifiant BACnet de l'objet, donc un seul décodeur côté serveur sert pour tous les objets.

## Solution

La solution répond, une par une, aux contraintes posées plus haut :

1. **Taille des trames :** faire tenir n'importe quel objet BACnet dans des trames LoRaWAN.
2. **Moment d'envoi :** décider quoi émettre et quand, avec un temps d'antenne limité.
3. **Lecture de l'automate :** n'utiliser que des services BACnet standards.
4. **Détection des changements :** repérer ce qui a changé, y compris ce que le COV standard ne signale pas, comme un schedule.

Les quatre problèmes sont traités ci-dessous.

### Taille des trames

La trame doit pouvoir porter n'importe quelle propriété de n'importe quel objet BACnet : il faut donc connaître la taille maximale d'une valeur BACnet.

**Ce que la trame garde.** L'identifiant d'objet BACnet (4 octets), le numéro de propriété et la valeur avec son étiquette de type BACnet. Le reste disparaît : en-têtes IP, UDP et BVLC (annexe J), en-tête réseau NPDU (clause 6) et enveloppe du service ReadProperty (clause 20.1). Les octets conservés sont ceux du message BACnet, à l'identique ; seul un numéro de propriété au-delà de 127 est recodé, comme expliqué plus bas :

```
BACnet natif (17 octets) : 30 01 0C 0C 00 80 00 C8 19 55 3E 44 41 BF 0A 3D 3F
Pont         (10 octets) :             00 80 00 C8    55    44 41 BF 0A 3D
```

Ici, la Present_Value (55) de l'Analog Value 200 (00 80 00 C8) vaut 23,88 (44 annonce un REAL, suivi de 4 octets IEEE 754). Les tailles BACnet de cette section ont été calculées avec [bacnet-stack](https://github.com/bacnet-stack/bacnet-stack).

Le numéro de propriété tient sur 1 octet pour Present_Value (85). Mais BACnet définit des propriétés au-delà de 255, comme Property_List (371), et réserve aux constructeurs les numéros 512 à 4 194 303 (clause 21) : ce champ doit donc avoir une longueur variable, jusqu'à 3 octets.

**Codage du numéro de propriété.** Les premiers bits du premier octet donnent la longueur, sur le principe de l'UTF-8 :

```
0xxxxxxx                     1 octet  : 0 à 127         (Present_Value 85 → 55)
10xxxxxx xxxxxxxx            2 octets : 0 à 16 383      (Property_List 371 → 81 73)
11xxxxxx xxxxxxxx xxxxxxxx   3 octets : 0 à 4 194 303   (maximum → FF FF FF)
```

Les propriétés courantes tiennent sur 1 octet, toutes les propriétés standard sur 2 octets au plus, et la plage constructeur sur 3 octets au plus. L'étiquette BACnet aurait coûté un octet de plus sur chaque trame. Les numéros à partir de 4 194 304 sont réservés par ASHRAE, mais aucun n'est encore défini : le plus grand numéro standard de la version 2020 est 507 (device-uuid). Ce codage ne les couvre pas.

**Taille d'une valeur selon son type BACnet (clause 20.2)**

| Type BACnet | Taille encodée | Exemple de propriété |
|---|---|---|
| Null, Boolean | 1 octet | Out_Of_Service |
| Unsigned, Signed, Enumerated | 2 à 5 octets, 9 pour un Unsigned64 | Present_Value d'une Binary Value ou d'une Multi-state Value ; Record_Count d'un Audit Log (Unsigned64) |
| Real | 5 octets | Present_Value d'une Analog Value |
| Date, Time, Object Identifier | 5 octets | Local_Date et Local_Time du Device |
| Bit String | 3 octets pour 4 bits | Status_Flags |
| Double | 10 octets | Present_Value d'une Large Analog Value |
| Octet String | 1 à 2 octets + 1 par octet | IP_Address d'un Network Port |
| Character String | 2 à 3 octets + 1 par caractère ASCII | Object_Name, Description |
| Valeurs composées | Somme de leurs champs, avec leurs étiquettes | Start_Time d'un Trend Log (date et heure, 10 octets), Event_Parameters |
| Listes et tableaux | Variable, sans borne propre | Weekly_Schedule, Priority_Array, Object_List |

Hors chaînes, une valeur simple fait donc au plus 10 octets : avec les identifiants d'objet et de propriété, la trame fait au plus 18 octets avec l'octet d'âge (voir « Moment d'envoi ») et tient dans un message, même en SF12. Les chaînes, les listes, les tableaux et certaines valeurs composées n'ont pas de taille maximale dans BACnet ; au-delà de 253 octets, la longueur d'une chaîne prend 2 octets de plus (clause 20.2.1.3). Une réponse BACnet/IP non segmentée fait au plus 1 476 octets (clause 20.1.2.5), et au-delà BACnet segmente la réponse. Le pont doit donc pouvoir découper n'importe quelle valeur en plusieurs trames : 1 476 octets demanderaient une trentaine de trames de 51 octets.

**Sortes de trames.** Le FPort de chaque trame LoRaWAN dit au décodeur comment la lire, sans coûter d'octet :

| FPort | Contenu de la trame |
|---|---|
| 1 | Une ou plusieurs valeurs complètes |
| 2 | Un morceau de tableau ou de liste, la suite vient dans d'autres trames |
| 3 | Un morceau de tableau ou de liste qui contient le dernier élément |
| 4 | Un morceau de journal, à partir d'un numéro de séquence |
| 5 | Un morceau d'octets d'un élément trop gros (règle 3) |

Le FPort est le champ que LoRaWAN laisse à l'application pour distinguer ses sortes de messages : les valeurs 1 à 223 lui appartiennent, sans sens imposé, et SCHC y place lui aussi son identifiant de règle (RFC 9011). Le pont utilise les FPort 1 à 5, à l'écart des ports 200 à 203 des paquets de la LoRa Alliance.

**Plusieurs valeurs dans une trame.** Après l'octet d'âge (voir « Moment d'envoi »), une trame de FPort 1 enchaîne les valeurs : identifiant d'objet, numéro de propriété, valeur, puis la suivante. Une valeur d'un type simple se délimite seule, par son étiquette. Toute autre valeur est encadrée par les étiquettes d'ouverture et de fermeture 3E et 3F, celles de la réponse ReadProperty : 2 octets de plus, pour ces valeurs seulement. Le décodeur sépare ainsi les valeurs sans connaître leur type, même celles d'une propriété constructeur. Regrouper fait gagner du temps d'antenne, car chaque trame paie son préambule et 13 octets d'en-tête LoRaWAN : en SF12, trois valeurs coûtent 4,4 s en trois trames et 2,1 s dans une seule.

**Découpage des grandes valeurs.** Trois règles s'appliquent dans l'ordre :

1. **Les valeurs qui tiennent dans une trame partent entières**, seules ou regroupées, sans en-tête de fragment (FPort 1).
2. **Un tableau ou une liste trop grands sont découpés selon leurs éléments BACnet.** Après l'octet d'âge, chaque trame porte l'index du premier élément, puis autant d'éléments entiers qu'elle peut en contenir, comme ReadProperty lit un tableau case par case avec un index (clause 15.5). Une liste n'a pas d'index : la trame porte alors la position du premier élément, à partir de 1, comme ReadRange (clauses 12.1.5.2 et 15.8). Index et position suivent le code du numéro de propriété : 1 octet jusqu'à 127. La trame qui contient le dernier élément part en FPort 3 : le décodeur coupe alors le tableau ou la liste après lui, et une trame de FPort 3 sans élément suffit à les raccourcir, par exemple un Exception_Schedule qui perd un jour spécial. Chaque trame se décode seule, une trame perdue ne fait perdre que ses éléments, et le pont n'envoie que ce qui a changé : le seul jour spécial modifié d'un Exception_Schedule, ou, dans une liste où un ajout ou un retrait décale la suite, tout depuis le premier élément changé jusqu'à la fin. Le décodeur sépare les éléments grâce aux types de la clause 21 ; un type inconnu, celui d'une propriété constructeur, ne gêne que cette trame. BACnet procède déjà ainsi pour le Present_Value d'un Global Group trop grand pour un message : chaque élément part avec son index, sur plusieurs notifications (tableau 13-1b).
3. **En dernier recours, un élément trop gros est coupé en octets** (FPort 5), avec un en-tête d'1 octet repris de la segmentation BACnet (clause 20.1.2, more-follows et sequence-number) : un bit « suite » et un numéro de séquence sur 7 bits, soit jusqu'à 128 trames. La première trame porte aussi l'âge, l'objet et la propriété, les suivantes seulement l'en-tête et la suite des octets ; le pont ne découpe qu'un élément à la fois.

**Journaux.** Un journal (Log_Buffer d'un Trend Log, d'un Event Log…) ne fait que s'allonger, sans taille maximale, et chaque enregistrement porte un numéro de séquence (clause 15.8). La trame (FPort 4) porte le numéro de séquence du premier enregistrement, en codage BACnet natif, puis les enregistrements tels quels : le pont n'envoie que les nouveaux. Un enregistrement de Trend Log fait environ 20 octets (horodatage 12, valeur 5 à 7, état 3). En SF12, cela fait deux enregistrements par trame et une vingtaine par jour dans le budget TTN, quand un relevé toutes les 15 minutes en produit 96 ; en SF9, environ 150 passent par jour. Par défaut, le pont n'envoie donc pas les journaux : le serveur garde déjà l'historique des valeurs reçues, et un journal sert à combler un trou après une coupure, à la demande.

La taille des trames suit le débit du moment : [51 octets de SF10 à SF12, 115 en SF9](https://www.thethingsnetwork.org/docs/lorawan/regional-parameters/eu868/), [222 en SF8 et SF7](https://semtech.com/design-support/faq/faq-lorawan/P20). Une valeur incomplète est renvoyée au prochain changement, sans accusé de réception. À la différence de la [fragmentation SCHC](https://www.rfc-editor.org/rfc/rfc9011.html), qui coupe en morceaux de 10 octets et réclame les manquants par downlink, le pont n'utilise aucun downlink, et seules les trames de la règle 3 doivent être réassemblées.

Le coût : chaque trame répète l'objet, la propriété et l'index. Une semaine complète peut donc demander un peu plus d'octets qu'un découpage brut.

**Le Weekly_Schedule.** Il a un codage compact : chaque événement porte son jour, son heure et sa valeur. Il part en FPort 1, encadré par 3E et 3F comme toute valeur composée. Une trame ne porte que les jours modifiés ; les jours absents ne changent pas.

**Valeur des événements.** Chaque événement porte sa valeur avec son étiquette de type BACnet, comme une propriété : 1 octet pour NULL, 2 pour un mode, 5 pour un réel, 10 pour un Double. Un codage fixe sur 4 octets ne suffirait pas pour un Double et ne dirait pas si la valeur est un réel ou un entier. Un schedule trop long est découpé par jours entiers : avec des valeurs réelles, les 10 événements font 78 octets avec l'octet d'âge, soit 2 trames en SF12. La norme autorise dans un schedule n'importe quel type primitif, NULL compris (clause 12.24).

**Heure des événements.** L'heure tient sur 2 octets par défaut. Les minutes n'occupent que 6 bits de leur octet ; les 2 bits libres indiquent la précision, comme le type Time de BACnet (heure, minute, seconde, centième ; clause 20.2.13) :

```
octet 1 : jour (3 bits)       | heure (5 bits)
octet 2 : précision (2 bits)  | minute (6 bits)
octet 3 : seconde             si précision = 01 ou 10
octet 4 : centième            si précision = 10
précision = 11 : jour vide, rien ne suit
```

La valeur 11 signale un jour vide, sans heure ni valeur à la suite : la norme permet un jour sans événement, où le schedule prend sa valeur par défaut, Schedule_Default (clause 12.24). Sans ce code, un jour effacé serait lu comme un jour inchangé. Le jour va de 0 (lundi) à 6 (dimanche), comme les éléments 1 à 7 du Weekly_Schedule. La norme impose une heure précise dans un schedule, sans joker (clause 12.24) : ce codage n'a donc pas besoin de valeur « non précisée ». Un schedule réglé à la minute ne paie rien de plus, et un schedule réglé à la seconde ou au centième reste couvert.

**Jours spéciaux.** L'Exception_Schedule est un tableau de BACnetSpecialEvent : une période (date, plage de dates, motif mois-semaine-jour, ou renvoi vers un objet Calendar), une liste d'événements et une priorité de 1 à 16 (clause 12.24). Il passe avec le codage BACnet natif de chaque élément, découpé par éléments du tableau selon la règle 2. Le codage compact ci-dessus ne concerne que le Weekly_Schedule ; toute autre propriété passe de la même façon, avec le codage natif de sa valeur (clause 20.2).

**Décodage.** Une valeur simple se décode seule : son étiquette donne son type. Une valeur composée porte des étiquettes de contexte, numérotées mais sans type : pour nommer ses champs, le décodeur doit connaître les types de la clause 21, selon le type d'objet et la propriété. Il reste unique pour tous les équipements. Une propriété constructeur, dont la norme ne donne pas le type, se décode en étiquettes brutes, sans nom de champ.

**Une valeur, selon le format**

| Format | Taille | Ce que la trame identifie |
|---|---|---|
| BACnet/IP natif (réponse ReadProperty) | 23 octets, 51 avec IP et UDP | Objet et propriété BACnet |
| BACnet/IPv6 dans un tunnel [SCHC](https://resources.lora-alliance.org/home/ts010-1-0-0-ipv6-adaptation-layer) | 29 octets au mieux, si les en-têtes IPv6 et UDP sont entièrement compressés | Objet et propriété BACnet |
| [Watteco ZCL](https://github.com/TheThingsNetwork/lorawan-devices/blob/master/vendor/nke-watteco/presso-sensor.js), rapport standard d'un réel | 11 octets | Cluster et attribut ZCL |
| [Cayenne LPP](https://developer.mydevices.com/docs/lorawan/cayenne-lpp), température | 4 octets | Un canal numéroté par convention ; valeur sur 2 octets au dixième de degré |
| Pont | 11 octets, dont 1 d'âge | Objet et propriété BACnet |

**Un schedule de semaine de 10 événements**

| Format | Taille | Tient dans un message de 51 octets |
|---|---|---|
| BACnet/IP natif (réponse ReadProperty) | 102 octets, 130 avec IP et UDP | Non |
| BACnet/IPv6 dans un tunnel SCHC | 108 octets au mieux | Non, il faut fragmenter |
| Pont | 48 octets : 1 d'âge, 5 d'en-tête, 2 d'encadrement, puis 4 par événement (valeur typée) | Oui, jusqu'à 10 événements à valeur entière |

**Position par rapport aux autres travaux**

- Comme le ZCL utilisé par Watteco, la trame porte des identifiants standards : un seul décodeur suffit. Le ZCL contient d'ailleurs des [clusters dérivés de BACnet](https://people.ece.cornell.edu/land/courses/ece4760/FinalProjects/s2011/kjb79_ajm232/pmeter/ZigBee%20Cluster%20Library.pdf) : la Present Value d'un Analog Input y porte l'identifiant 0x0055, soit 85, comme la propriété BACnet Present_Value.
- Cayenne LPP est plus compact, mais il perd l'identité de l'objet et la précision de la valeur. Le pont paie au moins 5 octets d'identité par valeur pour éviter un profil par équipement.
- Face au tunnel SCHC, le contenu BACnet est le même, sans l'enveloppe : une valeur est plus de deux fois et demie plus petite, et un schedule de semaine tient dans un seul message même en SF12. En contrepartie, côté LoRaWAN, la trame du pont n'est plus du BACnet : la norme n'admet une liaison non standard que si elle transporte le message BACnet complet (clause 22.1.4), ce que fait le tunnel.

### Moment d'envoi

Le pont envoie une valeur quand elle change, dans les limites de trois réglages par valeur et d'un budget de temps d'antenne global.

| Réglage | Rôle |
|---|---|
| Changement minimal | Ignorer les variations insignifiantes. Il reprend la propriété COV_Increment de l'objet BACnet quand elle existe ; sinon, tout changement compte. |
| Intervalle minimal | Éviter les rafales : une même valeur n'est pas renvoyée avant ce délai. |
| Intervalle maximal | Renvoyer la valeur même sans changement, pour prouver que le pont est vivant et rattraper les trames perdues. |

Ces trois réglages reprennent le modèle de rapport du [ZCL](https://people.ece.cornell.edu/land/courses/ece4760/FinalProjects/s2011/kjb79_ajm232/pmeter/ZigBee%20Cluster%20Library.pdf), celui des capteurs Zigbee et Watteco ; le seuil reprend le COV_Increment de BACnet, et l'intervalle maximal joue le rôle du COV_Period, qui fait renvoyer une notification COV à intervalle régulier (clause 13.1).

**Budget de temps d'antenne.** Quel que soit le déclencheur, le pont décompte le temps d'antenne de chaque trame et n'émet que si son budget le permet. Le budget se recharge en continu, au rythme autorisé par le réseau. En attendant, une valeur qui change plusieurs fois n'est envoyée qu'une fois, avec sa dernière valeur. Quand plusieurs valeurs attendent, les changements d'état (Status_Flags, Event_State), c'est-à-dire les alarmes et les défauts, partent d'abord, puis toutes les autres valeurs ; dans chaque groupe, la plus ancienne part la première.

**Ce que le pont envoie.** Le format porte tous les objets, mais le budget ne permet pas de tout envoyer : en SF12, un message d'une valeur occupe environ 1,5 s d'antenne, et les 30 s de TTN en permettent une vingtaine par jour ; regrouper les valeurs en fait passer davantage. Par défaut, le pont envoie donc les propriétés que BACnet signale par COV pour chaque type d'objet (tableau 13-1), comme Present_Value et Status_Flags, ainsi que les schedules. Les autres propriétés s'ajoutent à la demande, par un réglage du pont.

**Âge des valeurs.** Une valeur peut donc attendre : avec une vingtaine de messages par jour, un message part en moyenne toutes les 70 minutes. Le pont n'a pas l'heure, mais il mesure les durées. Les trames de FPort 1 à 3 commencent par un octet d'âge : le temps écoulé, en minutes, depuis le plus ancien changement qu'elles portent, de 0 à 254, et 255 au-delà. Pour un élément coupé en octets, cet octet suit l'en-tête de la première trame. Le serveur sait alors que chaque valeur a changé entre la réception moins l'âge et la réception. Cet octet coûte 2 % d'une trame de 51 octets. Les journaux n'en ont pas besoin : leurs enregistrements sont déjà horodatés.

### Lecture de l'automate

Le pont est un simple client de l'automate : il n'utilise que des services BACnet standards et laisse l'automate dire ce qu'il sait faire. Il reste lui-même un équipement BACnet conforme : il a son propre objet Device et répond à ReadProperty et au Who-Is (clause 22.1.5).

1. **Découverte :** au démarrage, le pont lit la liste des objets du Device (Object_List), case par case, pour connaître tous les objets sans configuration manuelle (clause 12.11). Il n'a pas besoin du numéro du Device : une lecture adressée au Device 4 194 303 vise l'équipement qui la reçoit, justement pour ceux qui n'envoient pas d'I-Am (clause 15.5.2).
2. **Services disponibles :** il lit la propriété Protocol_Services_Supported du Device, qui liste les services gérés par l'automate (clause 12.11).
3. **Lecture des valeurs :** il s'abonne en COV si l'automate le propose, avec SubscribeCOV pour les propriétés du tableau 13-1 (clause 13.14) et SubscribeCOVProperty pour une autre propriété (clause 13.15) ; sinon, il lit en ReadPropertyMultiple (clause 15.7) ; sinon, en ReadProperty (clause 15.5), que tout équipement BACnet doit accepter (clause 22.1.5).
4. **Schedules, tableaux et listes :** ils sont relus périodiquement par morceaux, avec l'index de tableau, ou avec ReadRange pour les listes : par position, ou par numéro de séquence pour un journal (clause 15.8).

Le COV est optionnel (clause 13.1), et le tableau 13-1 fixe, par type d'objet, les propriétés qu'il signale : Present_Value et Status_Flags pour une Analog Value ; le Schedule n'y figure pas. Pour une autre propriété, comme le Weekly_Schedule, SubscribeCOVProperty est optionnel lui aussi. Un abonnement peut se perdre au redémarrage de l'automate : la norme prévoit qu'on le renouvelle, et le pont le renouvelle avant son échéance. Comme [LoRaBAC](https://flows.nodered.org/node/@montagny/node-red-contrib-lorawan-bacnet), le pont agit en client BACnet, alors que la plupart des interfaces se posent en serveur.

**Limites.** Le pont ne lit que des propriétés. Le contenu d'un objet File, qui se lit par AtomicReadFile (clause 14.1), ne passe donc pas. Les notifications d'alarme non plus : il faudrait inscrire le pont comme destinataire dans l'automate, dans le Recipient_List d'un objet Notification Class, donc modifier l'automate. L'état d'alarme, lui, passe par les propriétés Event_State et Status_Flags. Enfin, un automate sans ReadRange ne livre une liste qu'en entier : au plus 1 476 octets s'il ne segmente pas ses réponses (clause 20.1.2.5).

### Détection des changements

Trois mécanismes se complètent, chacun là où il est le plus fort :

| Changement | Mécanisme |
|---|---|
| Objet ajouté, supprimé, renommé ou renuméroté, ou base restaurée | Le pont relit régulièrement la propriété Database_Revision du Device ; quand elle augmente (clause 12.11), il relit Object_List. |
| Valeur suivie par un abonnement COV (SubscribeCOV ou SubscribeCOVProperty), comme la Present_Value d'une Analog Value | L'automate prévient le pont par une notification COV. |
| Toute valeur sans COV : valeur simple, schedule, tableau ou liste | Le pont relit la valeur et la compare à la dernière version envoyée : directement pour une valeur simple, par l'empreinte (CRC) de chaque élément pour un schedule, un tableau ou une liste ; seuls les éléments modifiés partent. Pour un journal, il lit les enregistrements qui suivent le dernier numéro de séquence envoyé. |

La relecture passe par le réseau local et ne coûte aucun temps d'antenne. Le moment où le pont détecte un changement sert à l'octet d'âge ; pour une valeur relue, le vrai changement peut le précéder d'une période de relecture au plus. [LoRaBAC](https://github.com/SylvainMontagny/LoRaBAC) a une stratégie de downlink de la même famille, onChangeOfThisObjectValue, depuis sa version 1.7.0 ; ici, la comparaison se fait élément par élément.

## Exemple : un schedule de l'ECY arrive sur TTN

Le démonstrateur réunit quatre éléments. Chacun a été choisi pour une raison précise, et chacun impose ses propres contraintes :

| Élément | Rôle | Pourquoi ce choix | Ce qu'il impose |
|---|---|---|---|
| Automate Distech ECY-103 | Automate BACnet/IP du site |  |  |
| Raspberry Pi sous Raspberry Pi OS | Pont : client BACnet et traduction | Il fait tourner [bacnet-stack](https://github.com/bacnet-stack/bacnet-stack) sous Linux, a une interface réseau pour BACnet/IP et une liaison série pour le module radio, sans pilote à écrire | Sans Internet sur le site, il n'a pas l'heure par NTP : le pont ne mesure que des durées, ce qui suffit pour les intervalles, le budget et l'octet d'âge. |
| Module Seeed LoRa-E5 | Radio LoRaWAN du pont | Sa pile LoRaWAN est intégrée et se pilote par [commandes AT](https://files.seeedstudio.com/products/317990687/res/LoRa-E5%20AT%20Command%20Specification_V1.0.pdf) sur la liaison série | Le pont doit lui demander le débit courant (AT+DR) avant de dimensionner ses trames, et régler le FPort de chaque trame (AT+PORT). |
| Réseau TTN | Réception et décodage des trames |  | [30 s d'antenne en montée par jour](https://thethingsnetwork.org/forum/t/the-things-network-fair-use-policy/47689) et par équipement. Son décodeur traite chaque uplink séparément : les trames doivent se lire seules, et le réassemblage d'un découpage en octets se fait dans l'application. |

Schedule visé : du lundi au vendredi, Confort (1) de 07:30 à 18:00 et Éco (2) le reste du temps ; le week-end n'a aucun événement, et le schedule reste sur sa valeur par défaut, Éco (Schedule_Default).

1. L'exploitant écrit le schedule dans l'ECY, dans la propriété Weekly_Schedule de l'objet Schedule 1.
2. Le pont détecte le changement. Il relit régulièrement le Weekly_Schedule, compare l'empreinte de chaque jour à la dernière version envoyée et n'envoie que les jours modifiés : ici les cinq jours ouvrés, soit 10 événements et 48 octets, dans une seule trame.
3. TTN décode le message et affiche le schedule : jours, heures et valeurs.

## Résultats attendus

Le démonstrateur doit montrer qu'un schedule de l'ECY arrive décodé sur TTN, dans le budget radio et sans profil par équipement.

| Résultat attendu | Critère de réussite | Preuve |
|---|---|---|
| Schedule ECY → TTN | Le schedule décodé sur TTN est identique à celui lu dans l'ECY | Console TTN et lecture Yabe du même objet |
| Temps d'antenne | Proche du calcul en SF12 : environ 1,5 s pour une valeur et 2,8 s pour le schedule de 48 octets | Champ consumed_airtime des uplinks TTN |
| Budget TTN respecté | La consommation sur 24 h reste sous la limite de 30 s | Somme des consumed_airtime sur 24 h |
| Aucun profil par équipement | Un nouvel objet (par exemple AV 203) arrive décodé sans modifier le décodeur | Création de l'AV 203 dans l'ECY |

## Références

- ANSI/ASHRAE Standard 135-2020, BACnet — A Data Communication Protocol for Building Automation and Control Networks, ASHRAE : la norme de référence. Les clauses, tableaux et annexes cités dans ce document y renvoient.
- [LoRaWAN L2 1.0.4 (TS001-1.0.4)](https://resources.lora-alliance.org/technical-specifications/ts001-1-0-4-lorawan-l2-1-0-4-specification), LoRa Alliance : la couche MAC LoRaWAN, dont le champ FPort.
- [Fair Use Policy de TTN](https://thethingsnetwork.org/forum/t/the-things-network-fair-use-policy/47689) : 30 s d'antenne montante par jour et par équipement.
- [Paramètres régionaux EU868 (TTN)](https://www.thethingsnetwork.org/docs/lorawan/regional-parameters/eu868/) : 51 octets de charge utile de DR0 à DR2.
- [FAQ LoRaWAN de Semtech](https://semtech.com/design-support/faq/faq-lorawan/P20) : 222 octets de charge utile en SF7 et SF8.
- [RFC 9011](https://www.rfc-editor.org/rfc/rfc9011.html), IETF : SCHC sur LoRaWAN, sa fragmentation et son identifiant de règle placé dans le FPort.
- [Augmenting BACnet with LoRaWAN® Wireless IoT](https://resources.lora-alliance.org/whitepapers/augmenting-bacnet-with-lorawan-wireless-iot), livre blanc de la LoRa Alliance, 11 octobre 2021 : trois options d'intégration et quatre études de cas, dont Acklio.
- [TS010-1.0.0 IPv6 Adaptation Layer](https://resources.lora-alliance.org/home/ts010-1-0-0-ipv6-adaptation-layer), LoRa Alliance : le tunnel SCHC.
- [RAK7437 BACnet Gateway for LoRaWAN](https://docs.rakwireless.com/product-categories/wisgate/rak7437/overview/) : passerelle LoRaWAN-BACnet/IP.
- [Milesight, LoRaWAN to BACnet](https://www.milesight.com/iot/blog/lorawan-bacnet-technical-integration-bms) : passerelle LoRaWAN-BACnet.
- [MultiTech, LoRaWAN-to-BACnet Integration](https://multitech.com/?p=69296) : passerelle LoRaWAN-BACnet/IP.
- [LoRaBAC](https://github.com/SylvainMontagny/LoRaBAC) et son [nœud Node-RED](https://flows.nodered.org/node/@montagny/node-red-contrib-lorawan-bacnet) : interface LoRaWAN-BACnet en client BACnet, une configuration manuelle par type d'équipement.
- [Dragino RS485-LN](https://docs.dragino.com/docs/LoRaWAN-End-Node/io-controllers-sensor-nodes/rs485-ln/) : convertisseur RS485/Modbus → LoRaWAN.
- [Cayenne Low Power Payload](https://developer.mydevices.com/docs/lorawan/cayenne-lpp), myDevices : canal, type et valeur, 2 octets pour une température.
- [Codec nke Watteco Press'O](https://github.com/TheThingsNetwork/lorawan-devices/blob/master/vendor/nke-watteco/presso-sensor.js), dépôt d'appareils TTN : trame ZCL standard (commande, cluster, attribut, type, valeur).
- [ZigBee Cluster Library Specification](https://people.ece.cornell.edu/land/courses/ece4760/FinalProjects/s2011/kjb79_ajm232/pmeter/ZigBee%20Cluster%20Library.pdf), ZigBee Alliance, 2008 : clusters Input, Output et Value dérivés de BACnet.
- [bacnet-stack](https://github.com/bacnet-stack/bacnet-stack) : client BACnet du pont, et calcul des tailles des trames BACnet natives.
- [Spécification des commandes AT du LoRa-E5](https://files.seeedstudio.com/products/317990687/res/LoRa-E5%20AT%20Command%20Specification_V1.0.pdf), Seeed : pilotage du module radio.
- [Campus IoT](https://github.com/SylvainMontagny/campus-iot) : interface LoRaWAN ↔ BACnet et schedules iCal.

## Licence

Ce projet est sous licence MIT : voir [LICENSE](LICENSE).