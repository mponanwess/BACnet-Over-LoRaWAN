/**
 * @file
 * @brief BACnetCalendarEntry complex data type encode and decode
 *
 * Copie corrigée de src/bacnet/calendar_entry.c de bacnet-stack 1.8.0 :
 * seule bacapp_date_in_calendar_entry change, pour le Schedule
 * (Exception_Schedule, schedule.c) et le Calendar (Date_List, calendar.c).
 * Celle de bacnet-stack ne reconnaît pas :
 * - dans une date, le mois 13 (impair) ou 14 (pair), ni le jour 32
 *   (dernier du mois), 33 (impair) ou 34 (pair) (20.2.12, p. 847) ;
 * - dans un BACnetWeekNDay, les semaines 7, 8 et 9 : les 7 jours qui
 *   précèdent les 7, 14 ou 21 derniers jours du mois (21, p. 950) ;
 * - dans un BACnetDateRange, une date de début ou de fin non précisée :
 *   « any date up to and including the endDate », « any date after and
 *   including the startDate » (12.1, Unspecified Dates and Times, p. 163).
 *
 * @author Ondřej Hruška <ondra@ondrovo.com>
 * @author Steve Karg <skarg@users.sourceforge.net>
 * @author mponanwess <mponanwess@icloud.com>
 * @date May 2022
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stdint.h>
#include "bacnet/calendar_entry.h"
#include "bacnet/bacapp.h"
#include "bacnet/bacdcode.h"
#include "bacnet/bactimevalue.h"
#include "bacnet/datetime.h"
#include "bacnet/basic/sys/days.h"

/*
 * @brief Encode the BACnetCalendarEntry complex data
 *
 * BACnetCalendarEntry ::= CHOICE {
 *     date [0] Date,
 *     date-range [1] BACnetDateRange,
 *     weekNDay [2] BACnetWeekNDay
 * }
 *
 * @param apdu  Pointer to the buffer for encoding, or NULL for only length
 * @param value Pointer to the property data to be encoded.
 * @return bytes encoded or zero on error.
 */
int bacnet_calendar_entry_encode(
    uint8_t *apdu, const BACNET_CALENDAR_ENTRY *value)
{
    int len = 0;
    int apdu_len = 0;
    BACNET_OCTET_STRING octetstring = { 0 };

    switch (value->tag) {
        case BACNET_CALENDAR_DATE:
            len = encode_context_date(apdu, value->tag, &value->type.Date);
            apdu_len += len;
            break;
        case BACNET_CALENDAR_DATE_RANGE:
            len = bacnet_daterange_context_encode(
                apdu, value->tag, &value->type.DateRange);
            apdu_len += len;
            break;
        case BACNET_CALENDAR_WEEK_N_DAY:
            octetstring.value[0] = value->type.WeekNDay.month;
            octetstring.value[1] = value->type.WeekNDay.weekofmonth;
            octetstring.value[2] = value->type.WeekNDay.dayofweek;
            octetstring.length = 3;
            len = encode_context_octet_string(apdu, value->tag, &octetstring);
            apdu_len += len;
            break;
        default:
            /* do nothing */
            break;
    }

    return apdu_len;
}

/**
 * @brief Encodes into bytes from the calendar-entry structure
 *  a context tagged chunk (opening and closing tag)
 * @param apdu  Pointer to the buffer for encoding, or NULL for only length
 * @param tag_number - tag number to encode this chunk
 * @param value - calendar entry value to encode
 * @return  number of bytes encoded, or 0 if unable to encode.
 */
int bacnet_calendar_entry_context_encode(
    uint8_t *apdu, uint8_t tag_number, const BACNET_CALENDAR_ENTRY *value)
{
    int len = 0;
    int apdu_len = 0;

    if (value) {
        len = encode_opening_tag(apdu, tag_number);
        apdu_len += len;
        if (apdu) {
            apdu += len;
        }
        len = bacnet_calendar_entry_encode(apdu, value);
        apdu_len += len;
        if (apdu) {
            apdu += len;
        }
        len = encode_closing_tag(apdu, tag_number);
        apdu_len += len;
    }

    return apdu_len;
}

/**
 * @brief Decodes from bytes into the calendar-entry structure
 * @param apdu - buffer to hold the bytes
 * @param apdu_size - number of bytes in the buffer to decode
 * @param entry - calendar entry value to place the decoded values, or NULL
 *  to only get the length
 * @return number of bytes decoded, or BACNET_STATUS_REJECT
 */
int bacnet_calendar_entry_decode(
    const uint8_t *apdu, uint32_t apdu_size, BACNET_CALENDAR_ENTRY *entry)
{
    int apdu_len = 0;
    int len = 0;
    BACNET_TAG tag = { 0 };
    BACNET_OCTET_STRING octet_string = { 0 };
    BACNET_DATE *bdate = NULL;
    BACNET_DATE_RANGE *bdate_range = NULL;

    if (!apdu) {
        return BACNET_STATUS_REJECT;
    }
    if (apdu_size == 0) {
        /* empty list */
        return 0;
    }
    len = bacnet_tag_decode(&apdu[apdu_len], apdu_size - apdu_len, &tag);
    if (len <= 0) {
        return BACNET_STATUS_REJECT;
    }
    if (!(tag.context || tag.opening)) {
        return BACNET_STATUS_REJECT;
    }
    if (entry) {
        entry->tag = tag.number;
    }
    switch (tag.number) {
        case BACNET_CALENDAR_DATE:
            if (entry) {
                bdate = &entry->type.Date;
            }
            len = bacnet_date_context_decode(
                &apdu[apdu_len], apdu_size - apdu_len, tag.number, bdate);
            if (len <= 0) {
                return BACNET_STATUS_REJECT;
            }
            apdu_len += len;
            break;

        case BACNET_CALENDAR_DATE_RANGE:
            if (entry) {
                bdate_range = &entry->type.DateRange;
            }
            len = bacnet_daterange_context_decode(
                &apdu[apdu_len], apdu_size - apdu_len, tag.number, bdate_range);
            if (len <= 0) {
                return BACNET_STATUS_REJECT;
            }
            apdu_len += len;
            break;

        case BACNET_CALENDAR_WEEK_N_DAY:
            len = bacnet_octet_string_context_decode(
                &apdu[apdu_len], apdu_size - apdu_len, tag.number,
                &octet_string);
            if (len <= 0) {
                return BACNET_STATUS_REJECT;
            }
            apdu_len += len;
            /* additional checks for valid Week-n-Day */
            if (octet_string.length != 3) {
                return BACNET_STATUS_ERROR;
            }
            if (entry) {
                entry->type.WeekNDay.month = octet_string.value[0];
                entry->type.WeekNDay.weekofmonth = octet_string.value[1];
                entry->type.WeekNDay.dayofweek = octet_string.value[2];
            }
            break;
        default:
            /* none */
            return BACNET_STATUS_REJECT;
    }

    return apdu_len;
}

/**
 * @brief Decodes from bytes into the calendar-entry structure
 * a context tagged chunk (opening and closing tag)
 * @param apdu - buffer to hold the bytes
 * @param apdu_size - number of bytes in the buffer to decode
 * @param tag_number - tag number to encode this chunk
 * @param value - calendar entry value to place the decoded values, or NULL
 *  to only get the length
 *
 * @return number of bytes decoded, or BACNET_STATUS_REJECT
 */
int bacnet_calendar_entry_context_decode(
    const uint8_t *apdu,
    uint32_t apdu_size,
    uint8_t tag_number,
    BACNET_CALENDAR_ENTRY *value)
{
    int apdu_len = 0;
    int len = 0;

    if (bacnet_is_opening_tag_number(
            &apdu[apdu_len], apdu_size - apdu_len, tag_number, &len)) {
        apdu_len += len;
    } else {
        return BACNET_STATUS_REJECT;
    }
    len = bacnet_calendar_entry_decode(
        &apdu[apdu_len], apdu_size - apdu_len, value);
    if (len <= 0) {
        return BACNET_STATUS_REJECT;
    } else {
        apdu_len += len;
    }
    if (bacnet_is_closing_tag_number(
            &apdu[apdu_len], apdu_size - apdu_len, tag_number, &len)) {
        apdu_len += len;
    } else {
        return BACNET_STATUS_REJECT;
    }

    return apdu_len;
}

/* Un octet non précisé (X'FF') : la valeur est un joker (20.2.12) */
#define JOKER 0xFFU
/* L'année est gardée en 1900 + l'octet : 2155 pour X'FF' */
#define ANNEE_JOKER (BACNET_DATE_YEAR_EPOCH + JOKER)

/* Le mois d'un motif ou d'un BACnetWeekNDay : 13 impair, 14 pair */
static bool mois_correspond(const BACNET_DATE *date, uint8_t mois)
{
    if (mois == JOKER) {
        return true;
    }
    if (mois == 13U) {
        return (date->month % 2U) == 1U;
    }
    if (mois == 14U) {
        return (date->month % 2U) == 0U;
    }
    return mois == date->month;
}

/* Le jour d'un motif : 32 dernier du mois, 33 impair, 34 pair */
static bool jour_correspond(const BACNET_DATE *date, uint8_t jour)
{
    if (jour == JOKER) {
        return true;
    }
    if (jour == 32U) {
        return date->day == days_per_month(date->year, date->month);
    }
    if (jour == 33U) {
        return (date->day % 2U) == 1U;
    }
    if (jour == 34U) {
        return (date->day % 2U) == 0U;
    }
    return jour == date->day;
}

static bool jour_semaine_correspond(const BACNET_DATE *date, uint8_t jour)
{
    return jour == JOKER || jour == date->wday;
}

/* La semaine d'un BACnetWeekNDay (21, p. 950) : 1 à 5 comptées depuis le
   début du mois (jours 1-7, 8-14, 15-21, 22-28, 29-31), 6 à 9 depuis la
   fin (les 7 derniers jours, puis les 7 d'avant, etc.) */
static bool semaine_correspond(const BACNET_DATE *date, uint8_t semaine)
{
    unsigned restants;

    if (semaine == JOKER) {
        return true;
    }
    if (semaine >= 1U && semaine <= 5U) {
        return ((date->day - 1U) / 7U) + 1U == semaine;
    }
    if (semaine >= 6U && semaine <= 9U) {
        /* Jours après celui-ci dans le mois : 0 le dernier jour */
        restants = (unsigned)days_per_month(date->year, date->month) -
            date->day;
        return restants / 7U == (unsigned)(semaine - 6U);
    }
    return false;
}

/* Une date de BACnetDateRange non précisée : borne absente (12.1, p. 163) */
static bool date_non_precisee(const BACNET_DATE *date)
{
    return date->year == ANNEE_JOKER && date->month == JOKER &&
        date->day == JOKER;
}

/**
 * @brief Determine if a BACnetCalendarEntry includes a BACnetDate value
 * @param date - BACnetDate value to compare (a specific date)
 * @param entry - BACnetCalendarEntry value to compare
 * @return true if a BACnetCalendarEntry includes the BACnetDate value
 */
bool bacapp_date_in_calendar_entry(
    const BACNET_DATE *date, const BACNET_CALENDAR_ENTRY *entry)
{
    const BACNET_DATE *debut;
    const BACNET_DATE *fin;

    if (!date || !entry) {
        return false;
    }
    switch (entry->tag) {
        case BACNET_CALENDAR_DATE:
            /* Un motif : chaque octet est comparé à part, et tous ceux qui
               sont précisés doivent correspondre (12.9.6, p. 213) */
            return (entry->type.Date.year == ANNEE_JOKER ||
                       entry->type.Date.year == date->year) &&
                mois_correspond(date, entry->type.Date.month) &&
                jour_correspond(date, entry->type.Date.day) &&
                jour_semaine_correspond(date, entry->type.Date.wday);
        case BACNET_CALENDAR_DATE_RANGE:
            /* Bornes comprises ; le jour de la semaine n'y entre pas */
            debut = &entry->type.DateRange.startdate;
            fin = &entry->type.DateRange.enddate;
            return (date_non_precisee(debut) ||
                       datetime_compare_date(debut, date) <= 0) &&
                (date_non_precisee(fin) ||
                    datetime_compare_date(date, fin) <= 0);
        case BACNET_CALENDAR_WEEK_N_DAY:
            return mois_correspond(date, entry->type.WeekNDay.month) &&
                semaine_correspond(date, entry->type.WeekNDay.weekofmonth) &&
                jour_semaine_correspond(date, entry->type.WeekNDay.dayofweek);
        default:
            return false;
    }
}

/**
 * @brief Determine if two BACnetCalendarEntry are the same
 * @param value1 - BACnetCalendarEntry value to compare
 * @param value2 - BACnetCalendarEntry value to compare
 * @return true if both BACnetCalendarEntry are the same
 */
bool bacnet_calendar_entry_same(
    const BACNET_CALENDAR_ENTRY *value1, const BACNET_CALENDAR_ENTRY *value2)
{
    if (!value1 || !value2) {
        return false;
    }
    if (value1->tag != value2->tag) {
        return false;
    }
    switch (value1->tag) {
        case BACNET_CALENDAR_DATE:
            return datetime_compare_date(
                       &value1->type.Date, &value2->type.Date) == 0;
        case BACNET_CALENDAR_DATE_RANGE:
            return (datetime_compare_date(
                        &value1->type.DateRange.startdate,
                        &value2->type.DateRange.startdate) == 0) &&
                (datetime_compare_date(
                     &value1->type.DateRange.enddate,
                     &value2->type.DateRange.enddate) == 0);
        case BACNET_CALENDAR_WEEK_N_DAY:
            return (value1->type.WeekNDay.month ==
                    value2->type.WeekNDay.month) &&
                (value1->type.WeekNDay.weekofmonth ==
                 value2->type.WeekNDay.weekofmonth) &&
                (value1->type.WeekNDay.dayofweek ==
                 value2->type.WeekNDay.dayofweek);
        default:
            /* should be unreachable */
            return false;
    }
}
