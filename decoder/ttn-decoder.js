/*
 * ttn-decoder.js - Uplink payload formatter for The Things Stack.
 *
 * Decodes the frames of the BACnet to LoRaWAN bridge, format version 1 on
 * FPort 1, described in docs/interfaces.md. Each value of a frame:
 *   1 byte   age: minutes since the value changed, 255 = 255 or more
 *   4 bytes  BACnet object identifier: type on 10 bits, instance on 22
 *   1 byte   BACnet property identifier
 *   1 byte   length L of the value
 *   L bytes  value, BACnet encoding, tags included
 * The value is decoded for the primitive BACnet types, for Status_Flags and
 * for Weekly_Schedule. It is always given in hexadecimal too, in "raw".
 * Written in ECMAScript 5, which the formatter engine of TTN accepts.
 */

var FORMAT_FPORT = 1;
var RECORD_HEADER = 7;
var INSTANCE_RANGE = 4194304; /* 2 to the power 22 */

var OBJECT_TYPES = [
    "analog-input", "analog-output", "analog-value", "binary-input",
    "binary-output", "binary-value", "calendar", "command", "device",
    "event-enrollment", "file", "group", "loop", "multi-state-input",
    "multi-state-output", "notification-class", "program", "schedule",
    "averaging", "multi-state-value", "trend-log", "life-safety-point",
    "life-safety-zone", "accumulator", "pulse-converter", "event-log",
    "global-group", "trend-log-multiple", "load-control", "structured-view",
    "access-door", "timer", "access-credential", "access-point",
    "access-rights", "access-user", "access-zone", "credential-data-input",
    "network-security", "bitstring-value", "characterstring-value",
    "date-pattern-value", "date-value", "datetime-pattern-value",
    "datetime-value", "integer-value", "large-analog-value",
    "octetstring-value", "positive-integer-value", "time-pattern-value",
    "time-value", "notification-forwarder", "alert-enrollment", "channel",
    "lighting-output", "binary-lighting-output", "network-port",
    "elevator-group", "escalator", "lift", "staging", "audit-log",
    "audit-reporter", "color", "color-temperature"
];

var PROPERTIES = {
    21: "controlled-variable-value",
    36: "event-state",
    38: "exception-schedule",
    81: "out-of-service",
    85: "present-value",
    87: "priority-array",
    103: "reliability",
    108: "setpoint",
    111: "status-flags",
    123: "weekly-schedule",
    174: "schedule-default"
};

var PROP_PRESENT_VALUE = 85;
var PROP_STATUS_FLAGS = 111;
var PROP_WEEKLY_SCHEDULE = 123;
var BINARY_OBJECTS = { 3: true, 4: true, 5: true };
var DAYS = [
    "monday", "tuesday", "wednesday", "thursday", "friday", "saturday",
    "sunday"
];

function toHex(bytes, start, end) {
    var text = "";
    var i;
    for (i = start; i < end; i++) {
        text += (bytes[i] < 16 ? "0" : "") + bytes[i].toString(16).toUpperCase();
    }
    return text;
}

function pad(number, width) {
    var text = String(number);
    while (text.length < width) {
        text = "0" + text;
    }
    return text;
}

function unsignedAt(bytes, start, length) {
    var value = 0;
    var i;
    for (i = start; i < start + length; i++) {
        value = (value * 256) + bytes[i];
    }
    return value;
}

function signedAt(bytes, start, length) {
    var value = unsignedAt(bytes, start, length);
    if ((length > 0) && ((bytes[start] & 0x80) !== 0)) {
        value -= Math.pow(2, 8 * length);
    }
    return value;
}

/* IEEE 754 single precision, rounded to its 7 significant digits. */
function realAt(bytes, start) {
    var bits = unsignedAt(bytes, start, 4);
    var sign = (bits >= 2147483648) ? -1 : 1;
    var exponent = Math.floor(bits / 8388608) % 256;
    var fraction = bits % 8388608;
    var value;
    if (exponent === 255) {
        return null; /* infinity or not a number: JSON has none */
    }
    if (exponent === 0) {
        value = fraction * Math.pow(2, -149);
    } else {
        value = (1 + (fraction / 8388608)) * Math.pow(2, exponent - 127);
    }
    return sign * parseFloat(value.toPrecision(7));
}

/* IEEE 754 double precision. */
function doubleAt(bytes, start) {
    var high = unsignedAt(bytes, start, 4);
    var low = unsignedAt(bytes, start + 4, 4);
    var sign = (high >= 2147483648) ? -1 : 1;
    var exponent = Math.floor(high / 1048576) % 2048;
    var fraction = ((high % 1048576) * 4294967296) + low;
    if (exponent === 2047) {
        return null;
    }
    if (exponent === 0) {
        return sign * fraction * Math.pow(2, -1074);
    }
    return sign * (1 + (fraction / 4503599627370496)) *
        Math.pow(2, exponent - 1023);
}

/* Character string: the first byte is the character set, 0 for UTF-8. */
function characterString(bytes, start, length) {
    var encoded = "";
    var i;
    if (length === 0) {
        return "";
    }
    if (bytes[start] !== 0) {
        return toHex(bytes, start, start + length);
    }
    for (i = start + 1; i < start + length; i++) {
        encoded += "%" + (bytes[i] < 16 ? "0" : "") + bytes[i].toString(16);
    }
    try {
        return decodeURIComponent(encoded);
    } catch (e) {
        return toHex(bytes, start, start + length);
    }
}

/* Bit string: the first byte counts the unused bits of the last byte. */
function bitString(bytes, start, length) {
    var bits = [];
    var count;
    var i;
    if (length === 0) {
        return bits;
    }
    count = ((length - 1) * 8) - bytes[start];
    for (i = 0; i < count; i++) {
        bits.push((bytes[start + 1 + Math.floor(i / 8)] & (0x80 >> (i % 8))) !== 0);
    }
    return bits;
}

/* Date: year since 1900, month, day, day of week; 255 means any. */
function dateAt(bytes, start) {
    var year = bytes[start] === 255 ? "*" : String(1900 + bytes[start]);
    var month = bytes[start + 1] === 255 ? "*" : pad(bytes[start + 1], 2);
    var day = bytes[start + 2] === 255 ? "*" : pad(bytes[start + 2], 2);
    return year + "-" + month + "-" + day;
}

/* Time: hour, minute, second, hundredths; 255 means any. */
function timeAt(bytes, start) {
    var parts = [];
    var i;
    for (i = 0; i < 4; i++) {
        parts.push(bytes[start + i] === 255 ? "*" : pad(bytes[start + i], 2));
    }
    return parts[0] + ":" + parts[1] + ":" + parts[2] + "." + parts[3];
}

/*
 * One BACnet tag. For an application tag, the content is in
 * bytes[start .. next[; a boolean carries its value in the tag itself.
 */
function readTag(bytes, pos, end) {
    var first;
    var tag;
    var lvt;
    var length;
    if (pos >= end) {
        throw new Error("tag beyond the value");
    }
    first = bytes[pos++];
    tag = {
        number: first >> 4,
        context: (first & 0x08) !== 0,
        opening: false,
        closing: false,
        start: 0,
        next: 0
    };
    lvt = first & 0x07;
    if (tag.number === 15) {
        if (pos >= end) {
            throw new Error("tag beyond the value");
        }
        tag.number = bytes[pos++];
    }
    if (tag.context && (lvt === 6 || lvt === 7)) {
        tag.opening = (lvt === 6);
        tag.closing = (lvt === 7);
        tag.start = pos;
        tag.next = pos;
        return tag;
    }
    if (!tag.context && (tag.number === 1)) {
        tag.boolean = (lvt === 1);
        tag.start = pos;
        tag.next = pos;
        return tag;
    }
    length = lvt;
    if (lvt === 5) {
        if (pos >= end) {
            throw new Error("tag beyond the value");
        }
        length = bytes[pos++];
        if (length === 254) {
            length = unsignedAt(bytes, pos, 2);
            pos += 2;
        } else if (length === 255) {
            length = unsignedAt(bytes, pos, 4);
            pos += 4;
        }
    }
    if (pos + length > end) {
        throw new Error("value shorter than its tag");
    }
    tag.start = pos;
    tag.next = pos + length;
    return tag;
}

/* Types of fixed size: real, double, date, time, object identifier. */
var FIXED_LENGTHS = { 4: 4, 5: 8, 10: 4, 11: 4, 12: 4 };

/* The value of an application tag. */
function applicationValue(bytes, tag) {
    var start = tag.start;
    var length = tag.next - tag.start;
    if ((FIXED_LENGTHS[tag.number] !== undefined) &&
        (length !== FIXED_LENGTHS[tag.number])) {
        throw new Error("application tag " + tag.number + " of " + length +
            " bytes");
    }
    switch (tag.number) {
    case 0:
        return null;
    case 1:
        return tag.boolean;
    case 2:
    case 9:
        return unsignedAt(bytes, start, length);
    case 3:
        return signedAt(bytes, start, length);
    case 4:
        return realAt(bytes, start);
    case 5:
        return doubleAt(bytes, start);
    case 6:
        return toHex(bytes, start, start + length);
    case 7:
        return characterString(bytes, start, length);
    case 8:
        return bitString(bytes, start, length);
    case 10:
        return dateAt(bytes, start);
    case 11:
        return timeAt(bytes, start);
    case 12:
        return {
            object_type: OBJECT_TYPES[Math.floor(unsignedAt(bytes, start, 4) / INSTANCE_RANGE)] ||
                Math.floor(unsignedAt(bytes, start, 4) / INSTANCE_RANGE),
            instance: unsignedAt(bytes, start, 4) % INSTANCE_RANGE
        };
    default:
        throw new Error("unknown application tag " + tag.number);
    }
}

/* Weekly_Schedule: 7 days, each a list of times and values. */
function weeklySchedule(bytes, start, end) {
    var week = {};
    var day = 0;
    var pos = start;
    var tag;
    var time;
    var events;
    while (pos < end) {
        tag = readTag(bytes, pos, end);
        if (!tag.opening || (day >= DAYS.length)) {
            throw new Error("unexpected tag in the weekly schedule");
        }
        pos = tag.next;
        events = [];
        for (;;) {
            tag = readTag(bytes, pos, end);
            if (tag.closing) {
                pos = tag.next;
                break;
            }
            if (tag.context || (tag.number !== 11)) {
                throw new Error("a time was expected in the weekly schedule");
            }
            time = timeAt(bytes, tag.start);
            tag = readTag(bytes, tag.next, end);
            if (tag.context) {
                throw new Error("a value was expected in the weekly schedule");
            }
            events.push({ time: time, value: applicationValue(bytes, tag) });
            pos = tag.next;
        }
        week[DAYS[day++]] = events;
    }
    return week;
}

/*
 * The value of a property: a primitive value, or a list of them. A value
 * built with context tags is left in "raw", except Weekly_Schedule.
 */
function decodeValue(bytes, start, end, type, property) {
    var values = [];
    var pos = start;
    var tag;
    var value;
    if (property === PROP_WEEKLY_SCHEDULE) {
        return weeklySchedule(bytes, start, end);
    }
    while (pos < end) {
        tag = readTag(bytes, pos, end);
        if (tag.context) {
            return undefined;
        }
        values.push(applicationValue(bytes, tag));
        pos = tag.next;
    }
    if (values.length !== 1) {
        return values;
    }
    value = values[0];
    if ((property === PROP_STATUS_FLAGS) && (value instanceof Array) &&
        (value.length === 4)) {
        return {
            in_alarm: value[0],
            fault: value[1],
            overridden: value[2],
            out_of_service: value[3]
        };
    }
    if ((property === PROP_PRESENT_VALUE) && BINARY_OBJECTS[type] &&
        (value === 0 || value === 1)) {
        return value === 1 ? "active" : "inactive";
    }
    return value;
}

function decodeUplink(input) {
    var bytes = input.bytes;
    var values = [];
    var warnings = [];
    var errors = [];
    var pos = 0;
    var identifier;
    var type;
    var property;
    var length;
    var start;
    var item;
    var value;
    var result;

    if (input.fPort !== FORMAT_FPORT) {
        return {
            errors: ["FPort " + input.fPort + " is not the format version 1"]
        };
    }
    while (pos < bytes.length) {
        if (pos + RECORD_HEADER > bytes.length) {
            errors.push("truncated value at byte " + pos);
            break;
        }
        identifier = unsignedAt(bytes, pos + 1, 4);
        type = Math.floor(identifier / INSTANCE_RANGE);
        property = bytes[pos + 5];
        length = bytes[pos + 6];
        start = pos + RECORD_HEADER;
        if (start + length > bytes.length) {
            errors.push("value at byte " + pos + " longer than the frame");
            break;
        }
        item = {
            age_min: bytes[pos],
            object_type: OBJECT_TYPES[type] || type,
            instance: identifier % INSTANCE_RANGE,
            property: PROPERTIES[property] || property,
            raw: toHex(bytes, start, start + length)
        };
        try {
            value = decodeValue(bytes, start, start + length, type, property);
            if (value !== undefined) {
                item.value = value;
            }
        } catch (e) {
            warnings.push(item.object_type + " " + item.instance + " " +
                item.property + ": " + e.message + ", see raw");
        }
        values.push(item);
        pos = start + length;
    }
    result = { data: { version: 1, values: values } };
    if (warnings.length > 0) {
        result.warnings = warnings;
    }
    if (errors.length > 0) {
        result.errors = errors;
    }
    return result;
}

/* For the tests under Node.js; the engine of TTN has no module. */
if (typeof module !== "undefined") {
    module.exports = { decodeUplink: decodeUplink };
}
