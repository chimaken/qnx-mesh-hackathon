/*
 * mesh_sensor.h — Simulated QNX sensor feed for Bridgewise Mesh bridge demo
 *
 * Generates heart-rate telemetry frames matching the hackathon demo scenario:
 * a simulated QNX medical device (patient monitor) sending heart-rate data
 * every 5 seconds through the mesh.
 */

#ifndef MESH_SENSOR_H
#define MESH_SENSOR_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Maximum JSON payload size for app_data body */
#define MESH_SENSOR_MAX_BODY 256

/* Sensor reading types */
typedef enum {
    MESH_SENSOR_HEART_RATE,
    MESH_SENSOR_SPO2,
    MESH_SENSOR_TEMPERATURE,
} mesh_sensor_type_t;

/* A single sensor reading */
typedef struct {
    mesh_sensor_type_t type;
    double value;
    uint64_t timestamp_ms;
    char unit[16];       /* e.g., "bpm", "%", "C" */
    char patient_id[32]; /* device/patient identifier */
} mesh_sensor_reading_t;

/*
 * Initialize the simulated sensor feed with a patient ID.
 */
void mesh_sensor_init(const char *patient_id);

/*
 * Generate the next simulated heart-rate reading.
 * Returns 0 on success, -1 on error.
 *
 * The simulator produces realistic values:
 *   - Normal resting HR: 60-100 bpm
 *   - Occasional spikes/drops to simulate real patient data
 *   - Timestamps increment by the configured interval
 */
int mesh_sensor_next_heart_rate(mesh_sensor_reading_t *reading);

/*
 * Encode a sensor reading into the JSON app_data body format expected by
 * the Bridgewise Mesh Cloud webhook mode.
 *
 * Output format: {"sensor":"heart_rate","value":72.5,"unit":"bpm","ts":1790700000000,"patient":"P001"}
 *
 * Returns bytes written to buf (excluding null terminator), or -1 on error.
 */
int mesh_sensor_encode_json(const mesh_sensor_reading_t *reading,
                            char *buf, size_t buf_max);

/*
 * Build the full app_data envelope plaintext as expected by RelayRouter::appData():
 *   {"ik":"<install_key>","seq":<n>,"op":"app_data","v":2,"sk":"<session_key>","body":"<base64>","ct":"application/json"}
 *
 * body is the base64-encoded JSON from mesh_sensor_encode_json().
 * Returns bytes written, or -1 on error.
 */
int mesh_sensor_build_app_data(const mesh_sensor_reading_t *reading,
                               const char *install_key,
                               uint64_t seq,
                               const char *session_key,
                               char *out, size_t out_max);

#ifdef __cplusplus
}
#endif

#endif /* MESH_SENSOR_H */