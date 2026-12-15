# Interfaces du pont

Ce document fixe les échanges entre les services du pont et le format des trames LoRaWAN. Il fait référence pour bacnet-client, l'orchestrateur, lora-modem et le décodeur TTN.

## Le bus MQTT

Les services échangent par le broker Mosquitto du service mqtt. Le broker n'écoute que sur l'adresse locale de la machine et n'a pas de persistance. Un service qui publie un message conservé le republie donc à chaque reconnexion.

| Topic | Publié par | Conservé | Contenu |
|---|---|---|---|
| `bridge/values` | bacnet-client | Non | Une valeur qui a changé |
| `bridge/bacnet/objects` | bacnet-client | Oui | Les objets de l'automate |
| `bridge/bacnet/status` | bacnet-client | Oui | L'état de bacnet-client |
| `bridge/modem/status` | lora-modem | Oui | L'état de la radio |
| `bridge/modem/tx` | orchestrator | Non | Une trame à envoyer |
| `bridge/modem/tx/result` | lora-modem | Non | Le compte rendu d'un envoi |

Tous les messages sont en JSON compact et partent en QoS 1. Les octets sont écrits en hexadécimal, en majuscules. Un service qui publie un état déclare cet état à « offline » comme message de dernière volonté. Le broker le publie si le service s'arrête sans prévenir.

## Les messages de bacnet-client

### bridge/values

```json
{"device":260001,"object":[2,1],"property":85,"index":null,"value":"4441BC0000","text":"23.500000","t_ms":5123456}
```

| Champ | Contenu |
|---|---|
| `device` | Numéro d'équipement BACnet de l'automate |
| `object` | Type et instance de l'objet BACnet |
| `property` | Numéro de la propriété BACnet |
| `index` | Index de tableau, ou `null` pour la propriété entière |
| `value` | La valeur encodée par BACnet, étiquettes comprises |
| `text` | La valeur lisible, pour le débogage seulement, ou `null` |
| `t_ms` | Instant du changement, en millisecondes de l'horloge monotone |

bacnet-client ne publie une valeur que si elle a changé depuis sa lecture précédente. Il republie toutes les valeurs toutes les `REFRESH_PERIOD_S` secondes, et après chaque reconnexion au broker. Tous les conteneurs partagent le noyau de la machine, donc la même horloge monotone : `t_ms` se compare directement à l'horloge de l'orchestrateur.

### bridge/bacnet/objects

```json
{"device":260001,"revision":34,"count":71,"objects":[[8,260001],[2,1],[17,1]]}
```

La liste des objets de l'automate, avec sa révision de base de données. `revision` vaut `null` si l'automate n'a pas de révision.

### bridge/bacnet/status

```json
{"state":"online","controller":"172.30.0.10","device":260001,"error":null}
```

| État | Signification |
|---|---|
| `online` | L'automate répond |
| `unreachable` | L'automate ne répond plus |
| `error` | L'automate répond par une erreur, décrite dans `error` |
| `offline` | bacnet-client est arrêté |

## L'échange entre l'orchestrateur et lora-modem

### bridge/modem/status

```json
{"state":"joined","dr":5,"sf":7,"bw_khz":125,"max_payload":222,"busy":false,"error":null}
```

| Champ | Contenu |
|---|---|
| `state` | `joining`, `joined`, `error` ou `offline` |
| `dr`, `sf`, `bw_khz` | Le débit courant, nécessaire au calcul du temps d'antenne |
| `max_payload` | La taille maximale d'une trame à ce débit, calculée par lora-modem selon la région radio |
| `busy` | `true` pendant un envoi, fenêtres de réception comprises |
| `error` | La dernière erreur, ou `null` |

### bridge/modem/tx

```json
{"id":17,"fport":1,"payload":"03008000015505..."}
```

`id` est un compteur de l'orchestrateur, repris dans le compte rendu.

### bridge/modem/tx/result

```json
{"id":17,"sent":true,"dr":5,"error":null}
```

En cas d'échec, `sent` vaut `false` et `error` donne la raison : radio occupée, duty cycle, pas de jonction ou trame trop longue. `dr` est le débit réellement utilisé, que l'ADR peut avoir changé.

### Les règles de l'échange

- **Une trame à la fois.** L'orchestrateur attend le compte rendu avant d'envoyer la trame suivante, au plus 30 secondes.
- **La trame est construite au dernier moment,** d'après le `max_payload` courant.
- **L'orchestrateur regroupe les valeurs avant d'envoyer.** Une trame part quand elle est pleine, quand aucune nouvelle valeur n'est arrivée depuis 500 ms, ou au plus tard 5 secondes après la première valeur en attente. Une rafale de valeurs remplit ainsi ses trames, et un changement isolé n'attend que le silence.
- **L'orchestrateur calcule le temps d'antenne** de chaque trame, avec la formule de Semtech, et tient le budget.
- **L'orchestrateur garde une session MQTT persistante.** S'il redémarre, le broker lui remet les valeurs publiées entre-temps.

## Le format des trames, version 1

Le FPort porte la version du format : le FPort 1 désigne la version 1. Une version future prendra un autre FPort, sans casser le décodeur existant.

Une trame enchaîne des valeurs entières, chacune dans ce format :

| Octets | Contenu |
|---|---|
| 1 | Âge : minutes écoulées depuis le changement de cette valeur, de 0 à 254, 255 au-delà |
| 4 | Identifiant d'objet BACnet, tel que BACnet l'encode : type sur 10 bits, instance sur 22 bits |
| 1 | Numéro de propriété BACnet, de 0 à 255 |
| 1 | Longueur L de la valeur, de 0 à 255 |
| L | La valeur, encodée par BACnet, étiquettes comprises |

### Un exemple

Les Status_Flags d'analog-value 1, changés il y a 1 minute, puis sa valeur 23,5, changée il y a 3 minutes. Les Status_Flags passent en premier, car ils signalent les alarmes. La trame fait 22 octets.

```
01  00800001  6F  03  82 0400         1 min, analog-value 1, Status_Flags, all false
03  00800001  55  05  44 41BC0000     3 min, analog-value 1, Present_Value, REAL 23.5
```

### La capacité d'une trame

Une valeur analogique occupe 12 octets.

| Taille maximale | Débits en EU868 | Valeurs analogiques par trame |
|---|---|---|
| 51 octets | SF10 à SF12 | 4 |
| 115 octets | SF9 | 9 |
| 222 octets | SF7 et SF8 | 18 |

### Les règles du format

- **Chaque valeur porte son âge.** Le serveur date chaque valeur à la minute près : instant de réception moins son âge.
- **L'octet de longueur permet de sauter une valeur** que le décodeur ne sait pas interpréter, comme une propriété constructeur.
- **Une trame ne contient que des valeurs entières.** Une valeur qui ne tient pas seule dans une trame au débit courant est ignorée et signalée dans le journal de l'orchestrateur. Elle repartira à son prochain changement, si le débit le permet.
- **Les propriétés numérotées au-delà de 255,** comme les propriétés constructeur, attendront une version future du format.
