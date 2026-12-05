/*
 * mesh_sensor.c — Simulated QNX heart-rate sensor feed
 *
 * Generates realistic patient monitor data for the hackathon demo scenario.
 */

#include "mesh_sensor.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

static char g_patient_id[32] = "P001";
static uint64_t g_base_ts_ms = 0;
static int g_reading_count = 0;

/* Simple base64 encoder for body field */
static const char b64_table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int base64_encode(const uint8_t *in, size_t in_len, char *out, size_t out_max)
{
    size_t needed = 4 * ((in_len + 2) / 3) + 1;
    if (out_max < needed) return -1;

    size_t i = 0, j = 0;
    while (i < in_len) {
        uint32_t a = in[i++];
        uint32_t b = (i < in_len) ? in[i++] : 0;
        uint32_t c = (i < in_len) ? in[i++] : 0;
        uint32_t triple = (a << 16) | (b << 8) | c;

        out[j++] = b64_table[(triple >> 18) & 0x3F];
        out[j++] = b64_table[(triple >> 12) & 0x3F];
        out[j++] = (i - 1 > in_len) ? '=' : b64_table[(triple >> 6) & 0x3F];
        out[j++] = (i > in_len)     ? '=' : b64_table[triple & 0x3F];
    }
    out[j] = '\0';
    return (int)j;
}

void mesh_sensor_init(const char *patient_id)
{
    if (patient_id && strlen(patient_id) > 0) {
        strncpy(g_patient_id, patient_id, sizeof(g_patient_id) - 1);
        g_patient_id[sizeof(g_patient_id) - 1] = '\0';
    }

    /* Use current time as base timestamp in milliseconds */
    g_base_ts_ms = (uint64_t)time(NULL) * 1000;
    g_reading_count = 0;

    srand((unsigned int)time(NULL));
}

int mesh_sensor_next_heart_rate(mesh_sensor_reading_t *reading)
{
    if (!reading) return -1;

    memset(reading, 0, sizeof(*reading));
    reading->type = MESH_SENSOR_HEART_RATE;

    /*
     * Simulate realistic heart rate:
     *   Base: 72 bpm, with small random variation ±8 bpm
     *   Every ~10th reading: a spike to 110-130 or drop to 45-55
     */
    double base_hr = 72.0;
    double variation = (rand() % 17 - 8); /* -8 to +8 */

    g_reading_count++;
    if (g_reading_count % 10 == 0) {
        /* Occasional anomaly for demo alert trigger */
        if (rand() % 2 == 0) {
            base_hr = 110.0 + (rand() % 21); /* 110-130 */
        } else {
            base_hr = 45.0 + (rand() % 11);  /* 45-55 */
        }
    }

    reading->value = base_hr + variation;
    if (reading->value < 30.0) reading->value = 30.0;
    if (reading->value > 200.0) reading->value = 200.0;

    reading->timestamp_ms = g_base_ts_ms + (uint64_t)(g_reading_count * 5000); /* 5s interval */
    strncpy(reading->unit, "bpm", sizeof(reading->unit) - 1);
    strncpy(reading->patient_id, g_patient_id, sizeof(reading->patient_id) - 1);

    return 0;
}

int mesh_sensor_encode_json(const mesh_sensor_reading_t *reading,
                            char *buf, size_t buf_max)
{
    if (!reading || !buf || buf_max < 64) return -1;

    const char *sensor_name = "unknown";
    switch (reading->type) {
        case MESH_SENSOR_HEART_RATE:   sensor_name = "heart_rate"; break;
        case MESH_SENSOR_SPO2:         sensor_name = "spo2"; break;
        case MESH_SENSOR_TEMPERATURE:  sensor_name = "temperature"; break;
    }

    int written = snprintf(buf, buf_max,
        "{\"sensor\":\"%s\",\"value\":%.1f,\"unit\":\"%s\","
        "\"ts\":%llu,\"patient\":\"%s\"}",
        sensor_name,
        reading->value,
        reading->unit,
        (unsigned long long)reading->timestamp_ms,
        reading->patient_id);

    if (written < 0 || (size_t)written >= buf_max) return -1;
    return written;
}

int mesh_sensor_build_app_data(const mesh_sensor_reading_t *reading,
                               const char *install_key,
                               uint64_t seq,
                               const char *session_key,
                               char *out, size_t out_max)
{
    if (!reading || !install_key || !session_key || !out || out_max < 128)
        return -1;

    /* Encode the sensor JSON as base64 for the body field */
    char json_body[MESH_SENSOR_MAX_BODY];
    int json_len = mesh_sensor_encode_json(reading, json_body, sizeof(json_body));
    if (json_len < 0) return -1;

    char b64_body[512];
    int b64_len = base64_encode((const uint8_t *)json_body, (size_t)json_len, b64_body, sizeof(b64_body));
    if (b64_len < 0) return -1;

    /*
     * Build the app_data envelope plaintext matching RelayRouter::appData() expectations:
     * {"ik":"<install_key>","seq":<n>,"op":"app_data","v":2,"sk":"<session_key>","body":"<base64>","ct":"application/json"}
     */
    int written = snprintf(out, out_max,
        "{\"ik\":\"%s\",\"seq\":%llu,\"op\":\"app_data\",\"v\":2,"
        "\"sk\":\"%s\",\"body\":\"%s\",\"ct\":\"application/json\"}",
        install_key,
        (unsigned long long)seq,
        session_key,
        b64_body);

    if (written < 0 || (size_t)written >= out_max) return -1;
    return written;
}