/*
 * test_decoder.js - Tests of the TTN decoder, with the test runner of
 * Node.js. The frames of the simulated chain were captured from lora-sim:
 * bacnet-sim, bacnet-client, orchestrator, lora-sim at SF12.
 */
"use strict";

const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const DECODER = path.join(__dirname, "../../decoder/ttn-decoder.js");
const { decodeUplink } = require(DECODER);

function decode(hex, fPort = 1) {
    return decodeUplink({ bytes: Array.from(Buffer.from(hex, "hex")), fPort });
}

function decodeClean(hex) {
    const result = decode(hex);
    assert.equal(result.errors, undefined, JSON.stringify(result.errors));
    assert.equal(result.warnings, undefined, JSON.stringify(result.warnings));
    return result.data.values;
}

const NO_FLAG = {
    in_alarm: false, fault: false, overridden: false, out_of_service: false,
};

/* Frames of the simulated chain, with their number of values */
const CHAIN_FRAMES = [
    ["000000000155054400000000", 1],
    ["00000000016F0382040000004000016F0382040000008000016F038204000000C000016F0382040000010000016F03820400", 5],
    ["00014000016F038204000009C000016F03820400000A0000016F03820400000BC000016F0382040000034000016F03820400", 5],
    ["00038000016F03820400000C0000016F038204000004C000016F03820400000C8000016F03820400000B4000016F03820400", 5],
    ["00044000016F0382040000030000016F03820400000040000155054400000000000080000155054442B4000000044000012600", 5],
    ["0000C00001550291000001000001550291000001400001550291000009C0000155028100000A00000155027100", 5],
    ["000BC00001550160000C000001550221000003400001550221010003800001550221010004C0000155022101", 5],
    ["000C8000015505B400000000000B40000155023100000440000155010000044000017B0E0E0F0E0F0E0F0E0F0E0F0E0F0E0F", 4],
    ["000300000155054400000000", 1],
    ["000080000155054442BE0000", 1],
];

test("example frame of the documentation", () => {
    assert.deepEqual(decodeClean("01008000016F03820400030080000155054441BC0000"), [
        {
            age_min: 1, object_type: "analog-value", instance: 1,
            property: "status-flags", raw: "820400", value: NO_FLAG,
        },
        {
            age_min: 3, object_type: "analog-value", instance: 1,
            property: "present-value", raw: "4441BC0000", value: 23.5,
        },
    ]);
});

test("every frame of the simulated chain decodes without error", () => {
    for (const [hex, count] of CHAIN_FRAMES) {
        assert.equal(decodeClean(hex).length, count, hex);
    }
});

test("value written during the chain run: 95", () => {
    const [value] = decodeClean(CHAIN_FRAMES[9][0]);
    assert.equal(value.object_type, "analog-value");
    assert.equal(value.property, "present-value");
    assert.equal(value.value, 95);
});

test("binary objects, empty bit string and empty character string", () => {
    const values = decodeClean(CHAIN_FRAMES[5][0]);
    assert.deepEqual(values.map((v) => [v.object_type, v.value]), [
        ["binary-input", "inactive"],
        ["binary-output", "inactive"],
        ["binary-value", "inactive"],
        ["bitstring-value", []],
        ["characterstring-value", ""],
    ]);
});

test("time, signed integer, null and an empty weekly schedule", () => {
    const values = decodeClean(CHAIN_FRAMES[7][0]);
    assert.equal(values[0].value, "00:00:00.00");
    assert.equal(values[1].value, 0);
    assert.equal(values[2].object_type, "schedule");
    assert.equal(values[2].value, null);
    assert.deepEqual(values[3].value, {
        monday: [], tuesday: [], wednesday: [], thursday: [], friday: [],
        saturday: [], sunday: [],
    });
});

test("empty exception schedule is an empty list", () => {
    const values = decodeClean(CHAIN_FRAMES[4][0]);
    assert.equal(values[4].property, "exception-schedule");
    assert.deepEqual(values[4].value, []);
});

test("weekly schedule with events", () => {
    /* Monday: 07:30 comfort (1), 18:00 economy (2); other days empty */
    const monday = "0E" + "B4071E0000" + "2101" + "B412000000" + "2102" + "0F";
    const week = monday + "0E0F".repeat(6);
    const hex = "00" + "04400001" + "7B" +
        (week.length / 2).toString(16).padStart(2, "0") + week;
    const [value] = decodeClean(hex);
    assert.deepEqual(value.value.monday, [
        { time: "07:30:00.00", value: 1 },
        { time: "18:00:00.00", value: 2 },
    ]);
    assert.deepEqual(value.value.sunday, []);
});

test("proprietary object type and unknown property stay numbers", () => {
    /* object type 128, instance 5, property 200, unsigned 7 */
    const [value] = decodeClean("0020000005C8022107");
    assert.equal(value.object_type, 128);
    assert.equal(value.instance, 5);
    assert.equal(value.property, 200);
    assert.equal(value.value, 7);
});

test("value built with context tags is given in raw only", () => {
    /* exception-schedule: opening tag 0, unsigned 1, closing tag 0 */
    const [value] = decodeClean("0004400001" + "26" + "04" + "0E21010F");
    assert.equal(value.property, "exception-schedule");
    assert.equal("value" in value, false);
    assert.equal(value.raw, "0E21010F");
});

test("malformed value gives a warning and keeps raw", () => {
    const result = decode("00008000015503420000");
    assert.equal(result.errors, undefined);
    assert.equal(result.warnings.length, 1);
    assert.equal(result.data.values[0].raw, "420000");
});

test("truncated frame is an error", () => {
    assert.equal(decode("01008000016F058204").errors.length, 1);
    assert.equal(decode("0100800001").errors.length, 1);
});

test("other FPort is an error", () => {
    assert.equal(decode("01008000016F03820400", 2).errors.length, 1);
});

test("decoder fits the 40 KB limit of TTN and stays in ECMAScript 5", () => {
    const source = fs.readFileSync(DECODER, "utf8");
    assert.ok(Buffer.byteLength(source) < 40960);
    /* without comments and strings: "notification-class" is a type name */
    const code = source
        .replace(/\/\*[\s\S]*?\*\//g, "")
        .replace(/\/\/.*$/gm, "")
        .replace(/"(?:[^"\\]|\\.)*"/g, "\"\"");
    assert.doesNotMatch(code, /\b(let|const|class)\b|=>|`/);
});
